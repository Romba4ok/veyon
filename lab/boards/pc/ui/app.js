"use strict";
// CaspianScreen: интерфейс. Данные - только из API программы (pc/admin.py), ничего не выдумываем.

const TOKEN = new URLSearchParams(location.search).get("t") || "";
const STATE_MS = 1000;   // как часто спрашиваем список устройств
const THUMB_MS = 3000;   // как часто обновляем превью в карточках
const $ = (s, el = document) => el.querySelector(s);
const esc = s => String(s ?? "").replace(/[&<>"']/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
const icon = (name, cls = "") => `<span class="i ${cls}" style="--i:url(icons/${name}.svg)" aria-hidden="true"></span>`;
const KIND = { ok: "Онлайн", warn: "Проблема", off: "Офлайн" };

let data = null;          // последний ответ /api/state
let loadError = "";       // программа не отвечает
let query = "";
const thumbs = new Map(); // ip -> objectURL последнего превью

// ---------- API ----------

async function api(path, body) {
  const r = await fetch(path, {
    method: body ? "POST" : "GET",
    headers: { "X-Token": TOKEN, ...(body ? { "Content-Type": "application/json" } : {}) },
    body: body ? JSON.stringify(body) : undefined,
  });
  if (!r.ok) {
    let msg = "Не удалось выполнить действие";
    try { msg = (await r.json()).error || msg; } catch { /* тело не JSON */ }
    throw new Error(msg);
  }
  return r.headers.get("Content-Type")?.startsWith("image/") ? r.blob() : r.json();
}

// ---------- общие куски ----------

const badge = (kind, extra = "") => `<span class="badge ${kind} ${extra}">${KIND[kind]}</span>`;
const title = b => b.title || b.name; // своё название или «Кабинет 605» из имени - считает программа (admin.py)
const devices = () => (data?.boards || []).filter(b => inGroupFilter(b) &&
  (!query || `${b.title} ${b.name} ${b.ip} ${b.group}`.toLowerCase().includes(query)));
const counts = () => {
  const all = data?.boards || [];
  return { total: all.length, ok: all.filter(b => b.kind === "ok").length,
           off: all.filter(b => b.kind === "off").length, warn: all.filter(b => b.kind === "warn").length };
};

function toast(text, kind = "info") {
  const el = document.createElement("div");
  el.className = `toast ${kind}`;
  el.innerHTML = `${icon(kind === "ok" ? "circle-check" : kind === "bad" ? "triangle-alert" : "info")}<div>${esc(text)}</div>`;
  $("#toasts").append(el);
  setTimeout(() => { el.classList.add("out"); el.addEventListener("animationend", () => el.remove()); }, kind === "bad" ? 6000 : 3500);
}

function statsHtml() {
  const c = data ? counts() : { total: "—", ok: "—", off: "—", warn: "—" }; // до первого ответа - прочерк, а не ноль
  const card = (cls, ic, value, label) => `
    <div class="stat"><div class="stat-icon ${cls}">${icon(ic, "i-lg")}</div>
      <div><div class="stat-value" data-stat="${cls}">${value}</div><div class="stat-label">${label}</div></div></div>`;
  return `<div class="stats">
    ${card("total", "tablet-smartphone", c.total, "Всего устройств")}
    ${card("ok", "circle-check", c.ok, "Онлайн")}
    ${card("off", "wifi-off", c.off, "Офлайн")}
    ${card("warn", "triangle-alert", c.warn, "Проблемы")}</div>`;
}

function updateStats() {
  const c = counts();
  for (const [k, v] of Object.entries(c)) {
    const el = document.querySelector(`[data-stat="${k}"]`);
    if (el && el.textContent !== String(v)) el.textContent = v;
  }
}

function emptyHtml(ic, head, text, action = "", tone = "") {
  return `<div class="empty"><div class="empty-icon ${tone}">${icon(ic, "i-lg")}</div>
    <h3>${head}</h3><p>${text}</p>${action}</div>`;
}

function systemStatus() {
  const box = $("#system"), t = $("#system-title");
  $("#system-version").textContent = data ? `Версия ${data.version}` : "";
  if ($("#about-version") && data) $("#about-version").textContent = `Версия ${data.version}`;
  box.classList.remove("ok", "bad");
  if (loadError) { box.classList.add("bad"); t.textContent = "Нет связи с программой"; }
  else if (data?.listening.ok) { box.classList.add("ok"); t.textContent = "Поиск устройств работает"; }
  else if (data?.listening.ok === false) { box.classList.add("bad"); t.textContent = "Поиск не работает"; }
}

// ---------- раздел «Устройства» ----------

function renderDevices(view) {
  view.innerHTML = `
    <div class="page-head">
      <div><h1 class="page-title">Устройства</h1>
        <p class="page-sub">Управляйте Android-устройствами легко и удобно</p></div>
      <button class="btn btn-primary btn-lg" data-act="connect">${icon("plus")}Подключить устройство</button>
    </div>
    <div id="banner"></div>
    ${statsHtml()}
    <div class="section-head"><h2 class="section-title">Устройства</h2><span class="count" id="dev-count"></span>
      <div class="chips" id="group-chips"></div></div>
    ${groupBarHtml()}
    <div id="devices"></div>`;
  updateDevices();
}

function cardHtml(b) {
  return `
    <label class="dc-check" data-act="selwrap" title="Выбрать для группового действия"><input type="checkbox" data-act="sel" aria-label="Выбрать ${esc(title(b))}"></label>
    <div class="preview"><img alt="Экран устройства ${esc(title(b))}">
      <div class="preview-empty">${icon("monitor-smartphone", "i-lg")}<span class="pe-text"></span></div>
      <div class="pv-note" hidden>${icon("triangle-alert", "i-sm")}<span class="pv-text"></span></div></div>
    <div class="dc-body">
      <div class="dc-top"><span class="badge"></span><span class="dc-group"></span><span class="dc-android"></span></div>
      <h3 class="dc-title"></h3>
      <div class="dc-foot"><span class="dc-ip"></span>
        <button class="icon-btn round" data-act="open" aria-label="Открыть управление">${icon("arrow-right", "i-sm")}</button></div>
    </div>`;
}

function fillCard(el, b) {
  const set = (sel, prop, v) => { const n = $(sel, el); if (n[prop] !== v) n[prop] = v; };
  const bd = $(".badge", el);
  if (bd.className !== `badge ${b.kind}`) { bd.className = `badge ${b.kind}`; bd.textContent = KIND[b.kind]; }
  set(".dc-title", "textContent", title(b));
  set(".dc-title", "title", b.name);
  set(".dc-ip", "textContent", `IP: ${b.ip}`);
  set(".dc-android", "textContent", b.android ? `Android ${b.android}` : "");
  set(".dc-group", "textContent", b.group || "");
  // текст проблемы - на самом превью, чтобы все карточки были одной высоты
  set(".pe-text", "textContent", b.kind === "off" ? "Нет связи" : b.kind === "warn" ? b.detail : "Загрузка экрана…");
  $(".pv-note", el).hidden = b.kind !== "warn";
  set(".pv-text", "textContent", b.kind === "warn" ? b.detail : "");
  set(".preview", "title", b.detail);
  const url = thumbs.get(b.ip), img = $("img", el), pv = $(".preview", el);
  if (url && b.kind !== "off") {
    if (img.src !== url) { img.onload = () => img.classList.add("on"); img.src = url; }
    pv.classList.add("has-image");
  } else {
    pv.classList.remove("has-image"); img.classList.remove("on");
  }
}

function updateDevices() {
  const box = $("#devices");
  if (!box) return;
  const banner = $("#banner");
  banner.innerHTML = data?.listening.ok === false
    ? `<div class="banner bad">${icon("triangle-alert")}<div><b>Поиск устройств не работает.</b> ${esc(data.listening.error)}. Закройте другую копию CaspianScreen и перезапустите программу.</div></div>` : "";
  if (!data) {
    if (loadError) {
      box.innerHTML = emptyHtml("wifi-off", "Нет связи с программой", "Окно не получает данные от CaspianScreen. Перезапустите программу.",
        `<button class="btn" data-act="retry">${icon("rotate-cw")}Повторить</button>`, "bad");
    } else if (!box.querySelector(".skeleton")) {
      box.innerHTML = `<div class="grid">${Array.from({ length: 4 }, () => `
        <div class="device-card skeleton"><div class="preview"></div>
          <div class="dc-body"><div class="sk-line" style="width:40%"></div><div class="sk-line" style="width:70%"></div></div></div>`).join("")}</div>`;
    }
    return;
  }
  updateStats();
  const list = devices();
  $("#dev-count").textContent = data.boards.length ? `${list.length} из ${data.boards.length}` : "";
  if (!data.boards.length) {
    if (!box.querySelector(".empty.none")) box.innerHTML = emptyHtml("tablet-smartphone", "Пока нет подключённых устройств",
      "Подключите первое Android-устройство, чтобы начать управление. Устройства в той же сети с запущенным CaspianScreen появятся здесь сами.",
      `<button class="btn btn-primary" data-act="connect">${icon("plus")}Подключить устройство</button>`).replace('class="empty"', 'class="empty none"');
    return;
  }
  if (!list.length) {
    if (!box.querySelector(".empty.nores")) box.innerHTML = emptyHtml("search", "Ничего не найдено",
      `Нет устройств, похожих на «${esc(query)}». Проверьте название, номер кабинета или IP-адрес.`,
      `<button class="btn" data-act="clear-search">Сбросить поиск</button>`, "neutral").replace('class="empty"', 'class="empty nores"');
    return;
  }
  let grid = $(".grid", box);
  if (!grid || grid.querySelector(".skeleton")) { box.innerHTML = '<div class="grid"></div>'; grid = $(".grid", box); }
  const seen = new Set();
  list.forEach((b, i) => {
    seen.add(b.ip);
    let el = grid.querySelector(`[data-ip="${CSS.escape(b.ip)}"]`);
    if (!el) {
      el = document.createElement("article");
      el.className = "device-card appear";
      el.dataset.ip = b.ip;
      el.style.animationDelay = `${Math.min(i, 8) * 30}ms`;
      el.tabIndex = 0;
      el.innerHTML = cardHtml(b);
    }
    if (grid.children[i] !== el) grid.insertBefore(el, grid.children[i] || null);
    fillCard(el, b);
  });
  [...grid.children].forEach(el => { if (!seen.has(el.dataset.ip)) el.remove(); });
  updateGroupUi();
}

// превью в карточках: по очереди, только для тех, кто на связи и снимает экран
async function thumbLoop() {
  for (;;) {
    if (route().name === "devices" && data) {
      for (const b of data.boards.filter(b => b.kind !== "off" && b.capture)) {
        try {
          const blob = await api(`/api/shot?ip=${encodeURIComponent(b.ip)}&w=480`);
          const old = thumbs.get(b.ip);
          thumbs.set(b.ip, URL.createObjectURL(blob));
          if (old) setTimeout(() => URL.revokeObjectURL(old), 1000);
        } catch { /* ошибка видна в статусе карточки: сервер её запомнил */ }
      }
      updateDevices();
    }
    await new Promise(r => setTimeout(r, THUMB_MS));
  }
}

// ---------- раздел «Трансляция» ----------

function renderStream(view) {
  view.innerHTML = `
    <div class="page-head"><div><h1 class="page-title">Трансляция</h1>
      <p class="page-sub">Экран и звук этого ПК на интерактивных досках</p></div></div>
    <div id="stream-err"></div>
    <div class="panel"><div class="panel-body">
      <h2 class="panel-title">Адрес для доски</h2>
      <p class="panel-text">Привязанная доска находит этот ПК сама, по имени. Если при привязке («Добавить компьютер») доска не нашла ПК, введите на ней этот адрес:</p>
      <div class="panel-row"><div class="field-box mono address" id="st-address">—</div>
        <button class="btn" data-act="copy-address">${icon("copy")}Скопировать</button></div>
      <p class="hint" style="margin-top:8px" id="st-live"></p>
    </div></div>
    <div class="panel"><div class="panel-body">
      <h2 class="panel-title">Имя для досок</h2>
      <p class="panel-text">Так этот ПК подписан в списке на доске. Номер кабинета в имени доска покажет крупно, например teacher-605.</p>
      <form class="panel-row" id="name-form"><input class="input" id="st-name" maxlength="40" autocomplete="off" aria-label="Имя ПК для досок" style="max-width:320px">
        <button class="btn btn-primary" type="submit">Сохранить</button></form>
    </div></div>
    <div class="panel"><div class="panel-body">
      <h2 class="panel-title">Работа программы</h2>
      <label class="check"><input type="checkbox" id="st-mute_pc" data-act="stream-opt">
        <span>Глушить звук на ПК во время трансляции<span class="hint">Звук играет только на доске, без эха.</span></span></label>
      <label class="check"><input type="checkbox" id="st-autostart" data-act="stream-opt">
        <span>Запускать вместе с Windows<span class="hint">Программа стартует в фоне, окно не открывается.</span></span></label>
      <p class="panel-text" style="margin-top:16px">Если закрыть окно, трансляция продолжит работать. Окно снова открывается щелчком по значку CaspianScreen в трее.</p>
      <div class="panel-row"><button class="btn btn-danger" data-act="quit">${icon("power")}Выйти из программы</button></div>
    </div></div>
    ${sourceHtml()}`;
  loadSources();
  $("#name-form").addEventListener("submit", e => {
    e.preventDefault();
    send("/api/stream", { name: $("#st-name").value }, "Имя сохранено").then(ok => ok && delete $("#st-name").dataset.edited);
  });
  $("#st-name").addEventListener("input", e => { e.target.dataset.edited = "1"; });
  updateStream();
}

function updateStream() {
  const st = data?.stream;
  if (!$("#st-address")) return;
  $("#stream-err").innerHTML = data && !st ? `<div class="banner warn">${icon("triangle-alert")}<div>Трансляция не запущена: окно открыто без неё.</div></div>` : "";
  if (!st) return;
  $("#st-address").textContent = st.address;
  if ($("#src-now")) $("#src-now").textContent = `Сейчас: ${st.source_label}`;
  $("#st-live").textContent = st.viewers
    ? `Сейчас смотрят: ${st.viewers}. Качество: ${st.quality} (подстраивается под сеть).`
    : "Сейчас никто не смотрит. Кодирование начнётся, когда подключится доска.";
  const name = $("#st-name");
  if (!name.dataset.edited && document.activeElement !== name) name.value = st.name; // не затираем то, что вводят
  for (const k of ["mute_pc", "autostart"]) $(`#st-${k}`).checked = st[k];
}

// ---------- раздел «Статистика» ----------

function renderStats(view) {
  view.innerHTML = `
    <div class="page-head"><div><h1 class="page-title">Статистика</h1>
      <p class="page-sub">Состояние устройств прямо сейчас</p></div></div>
    ${statsHtml()}
    <div class="section-head"><h2 class="section-title">Все устройства</h2></div>
    <div class="panel" id="stats-table"></div>`;
  updateStatsView();
}

function seenText(s) { return s < 5 ? "только что" : s < 60 ? `${s} с назад` : s < 3600 ? `${Math.floor(s / 60)} мин назад` : `${Math.floor(s / 3600)} ч назад`; }

function updateStatsView() {
  const box = $("#stats-table");
  if (!box || !data) return;
  updateStats();
  const list = devices();
  box.innerHTML = list.length ? `<table class="table">
      <thead><tr><th>Устройство</th><th>Группа</th><th>IP-адрес</th><th>Android</th><th>Состояние</th><th>Последний сигнал</th></tr></thead>
      <tbody>${list.map(b => `<tr data-ip="${esc(b.ip)}" title="${esc(b.detail)}">
        <td class="name">${esc(title(b))}</td><td class="muted">${esc(b.group || "—")}</td><td>${esc(b.ip)}</td><td>${esc(b.android || "—")}</td>
        <td>${badge(b.kind)}</td><td class="muted">${seenText(b.seen)}</td></tr>`).join("")}</tbody></table>`
    : emptyHtml("chart-column", data.boards.length ? "Ничего не найдено" : "Пока нечего показать",
        data.boards.length ? "Измените запрос в поиске." : "Статистика появится, когда в сети будет хотя бы одно устройство.", "", "neutral");
}

// ---------- раздел «Настройки» ----------

async function renderSettings(view) {
  view.innerHTML = `<div class="page-head"><div><h1 class="page-title">Настройки</h1>
    <p class="page-sub">Ключ доступа, ADB и поиск устройств</p></div></div><div id="settings"></div>`;
  let s;
  try { s = await api("/api/settings"); } catch (e) {
    $("#settings").innerHTML = emptyHtml("wifi-off", "Не удалось загрузить настройки", esc(e.message),
      `<button class="btn" data-act="retry">${icon("rotate-cw")}Повторить</button>`, "bad");
    return;
  }
  $("#settings").innerHTML = `
    <div class="panel"><div class="panel-body">
      <h2 class="panel-title">Ключ администратора</h2>
      <p class="panel-text">Устройства выполняют команды только с этим ключом. Чтобы управлять ими с другого ПК, скопируйте туда файл ключа.</p>
      <div class="panel-row"><div class="field-box mono" id="key" data-key="${esc(s.key)}">••••••••••••••••••••••••••••••••</div>
        <button class="btn" data-act="toggle-key">${icon("eye")}Показать</button>
        <button class="btn" data-act="copy-key">${icon("copy")}Скопировать</button></div>
      <p class="path">${esc(s.key_file)}</p>
    </div></div>
    <div class="panel"><div class="panel-body">
      <h2 class="panel-title">ADB</h2>
      <p class="panel-text">Нужен, чтобы подключать новые устройства и выключать их через ADB.</p>
      <div class="panel-row" style="margin-top:12px">${s.adb
        ? `<div class="banner ok" style="margin:0">${icon("circle-check")}<div>Найден: <span class="mono">${esc(s.adb)}</span></div></div>`
        : `<div class="banner warn" style="margin:0">${icon("triangle-alert")}<div><b>adb.exe не найден.</b> Скачайте Android platform-tools и положите adb.exe, AdbWinApi.dll и AdbWinUsbApi.dll рядом с CaspianScreen.exe.</div></div>`}</div>
    </div></div>
    <div class="panel"><div class="panel-body">
      <h2 class="panel-title">Поиск устройств</h2>
      <p class="panel-text">Устройства сами сообщают о себе в локальной сети по порту UDP ${s.port}. Если они не появляются, один раз выполните pc/allow-firewall.bat от имени администратора.</p>
      <div class="panel-row" style="margin-top:12px">${s.listening.ok
        ? `<div class="banner ok" style="margin:0">${icon("circle-check")}<div>Поиск работает</div></div>`
        : `<div class="banner bad" style="margin:0">${icon("triangle-alert")}<div>${esc(s.listening.error || "Поиск не запущен")}</div></div>`}</div>
    </div></div>
    ${keyRotationHtml(s)}`;
}

// ---------- раздел «О программе» ----------

function renderAbout(view) {
  view.innerHTML = `<div class="page-head"><div><h1 class="page-title">О программе</h1></div></div>
    <div class="panel"><div class="panel-body">
      <div class="about">${$(".brand-mark").outerHTML}
        <div><h2 class="panel-title" style="font-size:20px">CaspianScreen</h2>
          <p class="muted" id="about-version">${data ? `Версия ${esc(data.version)}` : ""}</p></div></div>
      <p class="panel-text" style="margin-top:16px">Трансляция экрана этого ПК на интерактивные доски и управление досками: экраны всех устройств, управление мышью, перезагрузка и выключение.</p>
      <ul class="credits">
        <li>Шрифт Inter — SIL Open Font License 1.1</li>
        <li>Иконки Lucide — лицензия ISC</li>
      </ul>
    </div></div>`;
}

// ---------- окно управления устройством ----------

let live = null; // { ip, alive } текущего окна управления

function renderDevice(view, ip) {
  const b = data?.boards.find(x => x.ip === ip);
  const tool = (act, ic, label, extra = "") => `<button class="qt-btn" data-act="${act}" ${extra} title="${label}" aria-label="${label}">${icon(ic)}<span>${label}</span></button>`;
  const tile = (attrs, ic, label, cls = "") => `<button class="tile ${cls}" ${attrs} data-online>${icon(ic, "i-lg")}<span>${label}</span></button>`;
  view.innerHTML = `
    <div class="dv" id="dv">
      <header class="dv-top">
        <button class="icon-btn" data-act="back" title="К списку устройств" aria-label="К списку устройств">${icon("arrow-left", "i-sm")}</button>
        <div class="dv-id">
          <div class="dv-name"><h1 class="dv-title" id="dv-title">${esc(b ? title(b) : ip)}</h1>
            <button class="icon-btn ghost" data-act="meta" title="Название и группа" aria-label="Изменить название и группу">${icon("pencil", "i-sm")}</button></div>
          <p class="dv-sub" id="dv-sub"></p></div>
        <div class="dv-top-right"><span id="dv-badge"></span>
          <button class="icon-btn" data-act="fullscreen" title="Во весь экран (F11)" aria-label="Во весь экран">${icon("maximize", "i-sm")}</button>
          <button class="icon-btn" data-act="popout" title="Открыть в отдельном окне" aria-label="Открыть в отдельном окне">${icon("external-link", "i-sm")}</button></div>
      </header>
      <div class="dv-work" id="dv-work">
        <nav class="qt" aria-label="Быстрые инструменты">
          ${tool("key", "arrow-left", "Назад", 'data-c="back" data-online')}
          ${tool("key", "house", "Домой", 'data-c="home" data-online')}
          ${tool("key", "layout-grid", "Приложения", 'data-c="recents" data-online')}
          <span class="qt-sep"></span>
          ${tool("kbd", "keyboard", "Клавиатура", 'id="qt-kbd" data-online')}
          ${tool("snapshot", "camera", "Снимок")}
          ${tool("fullscreen", "maximize", "Весь экран")}
        </nav>
        <section class="dv-stage-area" id="stage-area">
          <div class="stage" id="stage">
            <div class="screen" id="screen" tabindex="0" aria-label="Экран устройства: щелчок - касание, клавиатура ПК печатает на устройстве"><img id="frame" alt="Экран устройства" draggable="false">
              <div class="screen-state" id="screen-state"><div class="spinner"></div><h3>Загружаю экран…</h3></div>
              <div class="screen-off">${icon("wifi-off", "i-sm")}Нет связи с устройством. Команды недоступны, ждём его возвращения в сеть</div></div>
          </div>
          <div class="stage-hint" id="stage-hint"><span id="hint-text">Щелчок — касание · Перетаскивание — свайп · Клавиатура — ввод текста</span><span class="stage-stats" id="stage-stats"></span></div>
        </section>
        <div class="dv-panels" id="dv-panels">
          <div class="dv-tabs" role="tablist">
            <button type="button" class="on" data-tab="main" role="tab">Управление</button>
            <button type="button" data-tab="extra" role="tab">Устройство</button></div>
          <div class="dv-col" data-col="main">
            <h2 class="dv-col-title">Управление устройством</h2>
            <section class="card"><h3 class="card-title">${icon("power", "i-sm")}Питание и экран</h3>
              <div class="tiles">
                ${tile('data-act="cmd" data-c="wake" data-ok="Экран включается"', "sun", "Разбудить")}
                ${tile('data-act="cmd" data-c="sleep" data-ok="Экран гаснет"', "moon", "Погасить")}
                ${tile('data-act="power" data-how="reboot"', "rotate-cw", "Перезагрузить")}
                ${tile('data-act="power" data-how="poweroff"', "power", "Выключить", "danger")}
              </div></section>
            <section class="card"><h3 class="card-title">${icon("cast", "i-sm")}Трансляция на устройство</h3>
              <button class="btn btn-primary btn-wide" data-act="cmd" data-c="cast" data-ok="Устройство подключается к экрану этого ПК" data-online>${icon("monitor-smartphone")}Показать экран этого ПК</button>
              <button class="btn btn-wide" data-act="cmd" data-c="uncast" data-ok="Устройство возвращается к своему ПК" data-online>${icon("undo-2")}Вернуть прежний ПК</button></section>
            <section class="card"><h3 class="card-title">${icon("keyboard", "i-sm")}Ввод текста</h3>
              <form class="input-row" id="text-form"><input class="input" id="text" placeholder="Текст для поля на устройстве" autocomplete="off" data-online>
                <button class="icon-btn send" type="submit" aria-label="Отправить текст" title="Отправить" data-online>${icon("send")}</button></form>
              <p class="hint" title="Текст целиком заменяет содержимое поля, выбранного на устройстве. Чтобы печатать по буквам, щёлкните по экрану устройства и набирайте на клавиатуре ПК: работают Backspace, Enter, стрелки и Ctrl+V.">Заменит содержимое поля. По буквам — щёлкните по экрану и печатайте.</p></section>
          </div>
          <div class="dv-col" data-col="extra">
            <section class="card"><h3 class="card-title">${icon("volume-2", "i-sm")}Звук и яркость</h3>
              <label class="slider"><span class="sl-head">${icon("volume-2", "i-sm")}Громкость<b id="dv-vol-v">—</b></span><input type="range" min="0" max="100" step="5" id="dv-vol" disabled></label>
              <label class="slider"><span class="sl-head">${icon("sun", "i-sm")}Яркость<b id="dv-bright-v">—</b></span><input type="range" min="0" max="100" step="5" id="dv-bright" disabled></label>
              <p class="hint" id="dv-bright-hint" hidden>Яркость недоступна: на устройстве «Удалённое управление» → «Яркость с ПК».</p></section>
            <section class="card"><h3 class="card-title">${icon("message-square", "i-sm")}Действия на устройстве</h3>
              <button class="btn btn-wide" data-act="dv-msg" data-online>${icon("message-square")}Сообщение на экране…</button>
              <form class="input-row" id="url-form"><input class="input" id="dv-url" placeholder="Сайт: school.ru" autocomplete="off" data-online>
                <button class="icon-btn send" type="submit" aria-label="Открыть сайт" title="Открыть сайт" data-online>${icon("external-link")}</button></form>
              <div class="input-row"><select class="input" id="dv-app" data-online><option value="">Приложение…</option></select>
                <button class="icon-btn send" data-act="dv-launch" aria-label="Запустить приложение" title="Запустить приложение" data-online>${icon("play")}</button></div></section>
            <section class="card"><h3 class="card-title">${icon("settings", "i-sm")}Обслуживание</h3>
              <div class="mini-grid">
                <button class="btn" data-act="meta">${icon("tag", "i-sm")}Название и группа</button>
                <button class="btn" data-act="nettest" data-online>${icon("activity", "i-sm")}Проверить связь</button>
                <button class="btn" data-act="dv-update" data-online>${icon("download", "i-sm")}Обновить приложение</button>
                <button class="btn btn-danger" data-act="power" data-how="adb">${icon("zap", "i-sm")}Выключить (ADB)</button>
              </div></section>
            <section class="card"><h3 class="card-title">${icon("info", "i-sm")}Об устройстве</h3>
              <dl class="info" id="dv-info"></dl><p class="hint" id="dv-version"></p></section>
          </div>
        </div>
      </div>
    </div>`;
  view.classList.add("dv-mode");
  document.querySelectorAll(".dv-tabs button").forEach(t => t.addEventListener("click", () => setTab(t.dataset.tab)));
  updateDevice();
  live = { ip, alive: true, ratio: 16 / 9, info: {} };
  layoutDevice();
  frameLoop(live);
  const img = $("#frame");
  let down = null;
  img.addEventListener("pointerdown", e => {
    const r = img.getBoundingClientRect(); // одна и та же рамка для нажатия и отпускания: сдвиг раскладки не искажает касание
    down = { x: e.clientX - r.left, y: e.clientY - r.top, t: performance.now(), r };
    img.setPointerCapture(e.pointerId);
    $("#screen").focus({ preventScroll: true }); // дальше клавиатура ПК печатает на устройстве
  });
  keyboard($("#screen"), live);
  mouse(img, live);
  deviceExtras(live);
  img.addEventListener("pointerup", e => {
    if (!down) return;
    const r = down.r, x1 = e.clientX - r.left, y1 = e.clientY - r.top;
    ripple(x1 + img.offsetLeft, y1 + img.offsetTop);
    send("/api/cmd", { ip, x0: down.x, y0: down.y, x1, y1, ms: performance.now() - down.t, w: r.width, h: r.height });
    down = null;
  });
  $("#text-form").addEventListener("submit", e => {
    e.preventDefault();
    const t = $("#text").value;
    if (!t) return;
    send("/api/cmd", { ip, c: "text", t }, "Текст отправлен").then(ok => ok && ($("#text").value = ""));
  });
}

// ---------- раскладка окна устройства ----------
// wide - четыре колонки (инструменты | экран | управление | устройство); tabs - две последние объединены во вкладки;
// stack - узкое окно: панели под экраном. Выбор - по ширине окна и пропорциям экрана устройства, а не по координатам.
const TOOLS_W = 76, TABS_W = 380, GAP = 16, PAD = 24;

// сколько места по ширине остаётся экрану устройства в текущей раскладке
function stageRoom(work) {
  const W = work.clientWidth - PAD * 2, m = work.dataset.mode;
  const z = +work.style.getPropertyValue("--z") || 1;
  if (m === "stack") return W - 64 - GAP;
  if (m === "tabs") return W - (TOOLS_W + TABS_W) * z - GAP * 2;
  return W - TOOLS_W * z - parseInt(work.style.getPropertyValue("--pw")) - parseInt(work.style.getPropertyValue("--ew")) - GAP * 3;
}

function layoutDevice() {
  const work = $("#dv-work");
  if (!live || !work) return;
  const W = work.clientWidth, H = work.clientHeight - PAD * 2 - 34; // 34 - подсказка под экраном
  // на широком мониторе панели просторнее; экран при этом остаётся главным
  // 4K при масштабе Windows 100%: инструменты и панели крупнее, иначе мелкий текст рядом с огромным экраном
  const z = W >= 2600 ? Math.min(1.6, W / 1900) : 1;
  const [pw, ew] = (W >= 1700 ? [400, 360] : [360, 320]).map(v => Math.round(v * z));
  work.style.setProperty("--z", z);
  $("#dv")?.style.setProperty("--z", z); // шапка тоже крупнее
  work.style.setProperty("--pw", `${pw}px`);
  work.style.setProperty("--ew", `${ew}px`);
  const need = Math.min(H * live.ratio + 24, W * 0.62); // ширина, при которой экран не уменьшается ради панелей
  const wideRoom = W - TOOLS_W * z - pw - ew - GAP * 3 - PAD * 2;
  const mode = W < 900 ? "stack" : wideRoom >= Math.min(need, 520) ? "wide" : "tabs";
  if (work.dataset.mode !== mode) {
    work.dataset.mode = mode;
    if (mode === "wide") document.querySelectorAll(".dv-col").forEach(c => c.hidden = false);
    else setTab($(".dv-tabs .on")?.dataset.tab || "main");
  }
  fit();
}

function setTab(tab) {
  document.querySelectorAll(".dv-tabs button").forEach(b => b.classList.toggle("on", b.dataset.tab === tab));
  const wide = $("#dv-work")?.dataset.mode === "wide";
  document.querySelectorAll(".dv-col").forEach(c => c.hidden = !wide && c.dataset.col !== tab);
}

// ---------- клавиатура ПК -> устройство ----------
// Пока экран устройства в фокусе, буквы и служебные клавиши уходят на устройство по очереди, без перестановок.
// Буквы, набранные, пока предыдущий запрос в пути, склеиваются в один: быстрый набор не отстаёт.
const DEVICE_KEYS = new Set(["Backspace", "Delete", "Enter", "Tab", "ArrowLeft", "ArrowRight", "Home", "End"]); // как KEYS в admin.py

function keyboard(screen, me) {
  const q = [];
  let busy = false, lastErr = "", lastErrAt = 0;
  const flush = async () => {
    if (busy) return;
    busy = true;
    while (q.length && me.alive) {
      const it = q.shift();
      try { await api("/api/cmd", it.t !== undefined ? { ip: me.ip, c: "type", t: it.t } : { ip: me.ip, c: "key", k: it.k }); }
      catch (e) { // одна и та же ошибка на каждую букву - одно уведомление
        if (e.message !== lastErr || performance.now() - lastErrAt > 4000) toast(e.message, "bad");
        lastErr = e.message; lastErrAt = performance.now();
      }
    }
    busy = false;
  };
  const push = it => {
    const last = q[q.length - 1];
    if (it.t !== undefined && last?.t !== undefined) last.t += it.t; else q.push(it);
    flush();
  };
  screen.addEventListener("keydown", e => {
    if (e.ctrlKey || e.metaKey || e.altKey) return; // Ctrl+V - через paste ниже, остальные сочетания - браузеру
    if (e.key.length === 1) push({ t: e.key });      // буква любой раскладки, пробел, цифры, знаки
    else if (DEVICE_KEYS.has(e.key)) push({ k: e.key });
    else return;
    e.preventDefault();
  });
  screen.addEventListener("paste", e => {
    const t = e.clipboardData?.getData("text");
    if (t) push({ t: t.slice(0, 2000) });
    e.preventDefault();
  });
  const hint = $("#stage-hint"), text = $("#hint-text");
  screen.addEventListener("focus", () => { text.textContent = "Клавиатура → устройство: буквы, Backspace, Enter, стрелки, Ctrl+V"; hint.classList.add("on"); $("#qt-kbd")?.classList.add("on"); });
  screen.addEventListener("blur", () => { text.textContent = "Щелчок — касание · Перетаскивание — свайп · Клавиатура — ввод текста"; hint.classList.remove("on"); $("#qt-kbd")?.classList.remove("on"); });
}

function ripple(x, y) {
  const r = document.createElement("span");
  r.className = "ripple";
  r.style.left = `${x}px`; r.style.top = `${y}px`;
  $("#screen").append(r);
  r.addEventListener("animationend", () => r.remove());
}

function updateDevice() {
  const ip = route().ip, b = data?.boards.find(x => x.ip === ip);
  if (!$("#dv-sub")) return;
  const off = !b || b.kind === "off";
  const dv = $("#dv");
  if (dv && dv.classList.contains("offline") !== off) {
    dv.classList.toggle("offline", off);
    dv.querySelectorAll("[data-online]").forEach(el => el.disabled = off); // команды на недоступное устройство не шлём
  }
  if (!b) {
    $("#dv-sub").textContent = `IP: ${ip}`;
    $("#dv-badge").innerHTML = data ? badge("off", "badge-lg") : "";
    return;
  }
  if ($("#dv-title").textContent !== title(b)) $("#dv-title").textContent = title(b);
  const sub = [b.ip, b.android && `Android ${b.android}`, b.group].filter(Boolean).join(" · ");
  if ($("#dv-sub").textContent !== sub) $("#dv-sub").textContent = sub;
  if (live) { live.info.model = b.name; live.info.ip = b.ip; live.info.android = b.android; live.info.group = b.group; live.info.status = KIND[b.kind] + (b.detail ? `: ${b.detail}` : ""); renderInfo(live); }
  const html = badge(b.kind, "badge-lg");
  if ($("#dv-badge").innerHTML !== html) $("#dv-badge").innerHTML = html;
}

// экран устройства вписывается в свободное место с его настоящими пропорциями: без полос и искажений,
// поэтому координаты щелчка по картинке совпадают с координатами на устройстве
function fit() {
  const area = $("#stage-area"), screen = $("#screen");
  if (!live || !area || !screen) return;
  const stack = $("#dv-work")?.dataset.mode === "stack";
  const aw = stageRoom($("#dv-work")) - 20;                                    // рамка 10 px с каждой стороны
  const size = () => {
    const hintH = ($("#stage-hint")?.offsetHeight || 26) + 10;
    const ah = (stack ? window.innerHeight * 0.62 : area.clientHeight) - 20 - hintH;
    const w = Math.max(120, Math.min(aw, ah * live.ratio));
    screen.style.width = `${Math.round(w)}px`;
    screen.style.height = `${Math.round(w / live.ratio)}px`;
  };
  size();
  size(); // под узким экраном подпись переносится на несколько строк: второй проход - с её настоящей высотой
}
window.addEventListener("resize", layoutDevice);
document.addEventListener("fullscreenchange", layoutDevice);

async function frameLoop(me) {
  const img = $("#frame"), screen = $("#screen"), st = $("#screen-state");
  let prev = null;
  while (me.alive) {
    try {
      const want = Math.min(1920, Math.round(screen.clientWidth * devicePixelRatio / 64) * 64 || 1280);
      const t0 = performance.now();
      const blob = await api(`/api/shot?ip=${encodeURIComponent(me.ip)}&w=${want}`);
      me.times = [...(me.times || []), performance.now()].slice(-10);
      const fps = me.times.length > 1 ? (me.times.length - 1) / ((me.times.at(-1) - me.times[0]) / 1000) : 0;
      const st2 = $("#stage-stats");
      if (st2) st2.textContent = `${fps.toFixed(1)} к/с · ответ ${Math.round(performance.now() - t0)} мс`;
      if (!me.alive) break;
      const url = URL.createObjectURL(blob);
      await new Promise(r => { img.onload = r; img.onerror = r; img.src = url; });
      const ratio = img.naturalWidth / img.naturalHeight;
      if (ratio && Math.abs(ratio - me.ratio) > 0.01) { me.ratio = ratio; layoutDevice(); } // повернули устройство
      screen.classList.add("has-image");
      if (prev) URL.revokeObjectURL(prev);
      prev = url;
    } catch (e) {
      if (!me.alive) break;
      screen.classList.remove("has-image");
      if ($("#stage-stats")) $("#stage-stats").textContent = "";
      st.innerHTML = `${icon("monitor-smartphone", "i-lg")}<h3>Экран недоступен</h3><div>${esc(e.message)}</div>`;
      await new Promise(r => setTimeout(r, 1500));
    }
  }
  if (prev) URL.revokeObjectURL(prev);
}

async function send(path, body, okText) {
  try { await api(path, body); if (okText) toast(okText, "ok"); return true; }
  catch (e) { toast(e.message, "bad"); return false; }
}

// ---------- модальные окна ----------

function modal(html, onMount) {
  const root = $("#modal-root");
  root.innerHTML = `<div class="backdrop"><div class="modal" role="dialog" aria-modal="true">${html}</div></div>`;
  const close = () => { root.innerHTML = ""; document.removeEventListener("keydown", onKey); };
  const onKey = e => { if (e.key === "Escape") close(); };
  document.addEventListener("keydown", onKey);
  $(".backdrop", root).addEventListener("mousedown", e => { if (e.target.classList.contains("backdrop")) close(); });
  root.querySelectorAll("[data-close]").forEach(b => b.addEventListener("click", close));
  onMount?.($(".modal", root), close);
  ($("[autofocus]", root) || $(".modal", root).querySelector("button:not([data-close])"))?.focus();
}

function confirmPower(ip, how) {
  const b = data?.boards.find(x => x.ip === ip), name = esc(b ? title(b) : ip);
  const reboot = how === "reboot";
  modal(`
    <div class="modal-head"><div class="modal-icon ${reboot ? "" : "bad"}">${icon(reboot ? "rotate-cw" : how === "adb" ? "zap" : "power", "i-lg")}</div>
      <div><h2 class="modal-title">${reboot ? "Перезагрузить" : "Выключить"} «${name}»?</h2>
        <p class="modal-text">${reboot ? "Устройство пропадёт из сети примерно на минуту и вернётся само."
          : `Включить его снова можно только кнопкой на самом устройстве.${how === "adb" ? " Команда уйдёт через ADB, для этого на устройстве должна быть включена отладка по сети." : ""}`}</p></div></div>
    <div class="modal-foot"><button class="btn" data-close>Отмена</button>
      <button class="btn ${reboot ? "btn-primary" : "btn-danger-solid"}" id="go">${reboot ? "Перезагрузить" : "Выключить"}</button></div>`,
    (m, close) => $("#go", m).addEventListener("click", async e => {
      e.currentTarget.disabled = true;
      e.currentTarget.innerHTML = `<span class="spinner"></span>Отправляю…`;
      const ok = await send("/api/power", { ip, how }, reboot ? "Устройство перезагружается" : "Устройство выключается");
      if (ok) close(); else { e.currentTarget.disabled = false; e.currentTarget.textContent = reboot ? "Перезагрузить" : "Выключить"; }
    }));
}

function connectDialog() {
  // По коду - без кабеля и ADB: на устройстве «Удалённое управление» → «Показать код». ADB - запасной путь.
  let mode = "code", sel = "";
  const found = (data?.boards || []).filter(b => b.kind !== "off");
  const noAdb = data && !data.adb;
  modal(`
    <div class="modal-head"><div class="modal-icon">${icon("plus", "i-lg")}</div>
      <div><h2 class="modal-title">Подключить устройство</h2>
        <p class="modal-text">Один раз на каждое устройство: после этого оно показывает экран и принимает команды по Wi-Fi.</p></div>
      <button class="icon-btn modal-close" data-close aria-label="Закрыть">${icon("x", "i-sm")}</button></div>
    <div class="modal-body">
      <div class="segmented" role="tablist">
        <button type="button" class="on" data-mode="code">${icon("shield-check", "i-sm")}По коду</button>
        <button type="button" data-mode="net">${icon("wifi", "i-sm")}ADB по сети</button>
        <button type="button" data-mode="usb">${icon("usb", "i-sm")}ADB по USB</button></div>
      <div id="picks">${found.length ? `
        <div class="label">Найдены в сети</div>
        <div class="pick-list" role="listbox" aria-label="Устройства в сети">${found.map(b => `
          <button type="button" class="pick" role="option" data-pick="${esc(b.ip)}">${icon("tablet-smartphone", "i-sm")}
            <span class="pick-name">${esc(b.name)}</span><span class="pick-ip">${esc(b.ip)}</span></button>`).join("")}</div>`
        : `<div class="banner warn" style="margin:0">${icon("triangle-alert")}<div>Устройств в сети пока не видно. Откройте на устройстве CaspianScreen: оно появится здесь по имени через несколько секунд.</div></div>`}</div>
      <div id="mode-code">
        <label class="label" for="code">Код с экрана устройства</label>
        <input class="input code-input" id="code" inputmode="numeric" maxlength="7" placeholder="000 000" autocomplete="off">
        <p class="hint" style="margin-top:6px">На устройстве: CaspianScreen → «Удалённое управление» → «Показать код».</p></div>
      <div id="mode-net" hidden>
        <label class="label" for="ip">IP-адрес устройства</label>
        <input class="input" id="ip" placeholder="Например, 192.168.1.50" autocomplete="off">
        <p class="hint" style="margin-top:6px">На устройстве должна быть включена отладка по сети (порт 5555).</p></div>
      <div id="mode-usb" hidden><p class="hint">Подключите устройство кабелем к этому ПК и включите на нём отладку по USB. К ПК должно быть подключено только одно устройство.</p></div>
      <div id="adb-notes" hidden>
        ${noAdb ? `<div class="banner warn" style="margin:0 0 12px">${icon("triangle-alert")}<div><b>adb.exe не найден.</b> Положите adb.exe, AdbWinApi.dll и AdbWinUsbApi.dll из Android platform-tools рядом с CaspianScreen.exe.</div></div>` : ""}
        <div class="banner info" style="margin:0">${icon("info")}<div>Если на устройстве появится вопрос «Разрешить отладку?», отметьте «Всегда» и нажмите «Разрешить».</div></div></div>
      <div id="err"></div>
    </div>
    <div class="modal-foot"><button class="btn" data-close>Отмена</button>
      <button class="btn btn-primary" id="go">Подключить</button></div>`,
    (m, close) => {
      const go = $("#go", m), err = t => $("#err", m).innerHTML = t ? `<div class="banner bad" style="margin:0">${icon("triangle-alert")}<div>${esc(t)}</div></div>` : "";
      const setMode = md => {
        mode = md;
        m.querySelectorAll(".segmented button").forEach(x => x.classList.toggle("on", x.dataset.mode === md));
        $("#picks", m).hidden = md === "usb";
        $("#mode-code", m).hidden = md !== "code"; $("#mode-net", m).hidden = md !== "net"; $("#mode-usb", m).hidden = md !== "usb";
        $("#adb-notes", m).hidden = md === "code";
        go.disabled = md !== "code" && noAdb;
        err("");
        (md === "code" ? (sel ? $("#code", m) : null) : md === "net" ? $("#ip", m) : null)?.focus();
      };
      m.querySelectorAll(".segmented button").forEach(b => b.addEventListener("click", () => setMode(b.dataset.mode)));
      // выбор по имени: устройство само сообщает о себе в сети
      const mark = () => m.querySelectorAll(".pick").forEach(x => x.classList.toggle("on", x.dataset.pick === sel));
      m.querySelectorAll(".pick").forEach(p => p.addEventListener("click", () => {
        sel = p.dataset.pick;
        $("#ip", m).value = sel;
        mark(); err("");
        (mode === "code" ? $("#code", m) : $("#ip", m)).focus();
      }));
      $("#ip", m).addEventListener("input", () => { sel = $("#ip", m).value.trim(); mark(); });
      if (found.length === 1) { sel = found[0].ip; $("#ip", m).value = sel; mark(); } // одно устройство - сразу выбрано
      const run = async () => {
        err("");
        let path, body, ok;
        if (mode === "code") {
          const code = $("#code", m).value.replace(/\s/g, "");
          if (!sel) return err("Выберите устройство в списке выше.");
          if (!/^\d{6}$/.test(code)) { $("#code", m).focus(); return err("Введите 6 цифр кода с экрана устройства."); }
          [path, body, ok] = ["/api/pair", { ip: sel, code }, "Устройство подключено. Картинка экрана появится через несколько секунд."];
        } else {
          const ip = mode === "usb" ? "" : $("#ip", m).value.trim();
          if (mode === "net" && !/^\d{1,3}(\.\d{1,3}){3}$/.test(ip)) { $("#ip", m).focus(); return err("Введите IP-адрес в виде 192.168.1.50."); }
          [path, body, ok] = ["/api/setup", { ip }, "Устройство подключено. Оно появится в списке через несколько секунд."];
        }
        go.disabled = true;
        go.innerHTML = `<span class="spinner"></span>Подключаю…`;
        try {
          await api(path, body);
          close();
          toast(ok, "ok");
        } catch (e) {
          err(e.message);
          go.disabled = false;
          go.textContent = "Подключить";
        }
      };
      go.addEventListener("click", run);
      $("#ip", m).addEventListener("keydown", e => e.key === "Enter" && run());
      $("#code", m).addEventListener("keydown", e => e.key === "Enter" && run());
      setMode("code");
    });
}

// ---------- маршруты ----------

function route() {
  const [, name = "stream", ip] = location.hash.split("/");
  return { name, ip: ip && decodeURIComponent(ip) };
}

function render() {
  const r = route(), view = $("#view");
  if (live) live.alive = false;
  live = null;
  $("#app").classList.toggle("full", r.name === "device");
  document.querySelectorAll(".nav-item").forEach(a => a.classList.toggle("active", a.dataset.view === r.name));
  view.classList.remove("enter", "dv-mode"); void view.offsetWidth; view.classList.add("enter");
  view.scrollTop = 0;
  ({ stream: renderStream, devices: renderDevices, stats: renderStats, settings: renderSettings, about: renderAbout,
     journal: renderJournal, schedule: renderSchedule, host: renderHost, cast: renderCast, files: renderFiles,
     device: v => renderDevice(v, r.ip) }[r.name] || renderStream)(view);
}

// демонстрация: разделов управления досками нет ни в меню, ни по адресу
const DEMO_HIDDEN = ["devices", "device", "journal", "schedule", "stats", "settings"];
function applyDemo() {
  if (!data?.demo) return;
  document.querySelectorAll(".nav-item").forEach(a => { a.hidden = DEMO_HIDDEN.includes(a.dataset.view); });
  if (DEMO_HIDDEN.includes(route().name)) location.hash = "#/stream";
}

function update() {
  applyDemo();
  systemStatus();
  const r = route().name;
  if (r === "stream") updateStream();
  else if (r === "devices") updateDevices();
  else if (r === "stats") updateStatsView();
  else if (r === "device") updateDevice();
  else if (r === "journal") updateJournal();
  else if (r === "host") updateHost();
  else if (r === "cast") updateCast();
  else if (r === "files") updateFiles();
  updateControlBar();
  checkAlerts();
}

async function poll() {
  for (;;) {
    try { data = await api("/api/state"); loadError = ""; }
    catch (e) { loadError = e.message; }
    update();
    await new Promise(r => setTimeout(r, STATE_MS));
  }
}

// ---------- события ----------

document.addEventListener("click", e => {
  const el = e.target.closest("[data-act], .device-card, tbody tr[data-ip]");
  if (!el) return;
  const act = el.dataset.act;
  const ip = el.closest("[data-ip]")?.dataset.ip || route().ip;
  if (!act && el.dataset.ip) { location.hash = `#/device/${encodeURIComponent(el.dataset.ip)}`; return; }
  if (act === "open") { location.hash = `#/device/${encodeURIComponent(ip)}`; e.stopPropagation(); }
  else if (act === "connect") connectDialog();
  else if (act === "back") location.hash = "#/devices";
  else if (act === "power") confirmPower(ip, el.dataset.how);
  else if (act === "key") busy(el, send("/api/cmd", { ip, c: el.dataset.c }));
  else if (act === "cmd") busy(el, send("/api/cmd", { ip, c: el.dataset.c }, el.dataset.ok));
  else if (act === "fullscreen") document.fullscreenElement ? document.exitFullscreen() : document.documentElement.requestFullscreen().catch(() => toast("Полноэкранный режим недоступен", "bad"));
  else if (act === "kbd") { $("#screen").focus(); toast("Печатайте на клавиатуре: текст уйдёт в поле, где на устройстве стоит курсор"); }
  else if (act === "snapshot") snapshot();
  else if (act === "popout") { window.open(`/?t=${encodeURIComponent(TOKEN)}#/device/${encodeURIComponent(ip)}`, "_blank", "width=1280,height=820"); }
  else if (act === "retry") render();
  else if (act === "clear-search") { $("#search").value = ""; query = ""; update(); }
  else if (act === "toggle-key") {
    const k = $("#key"), shown = k.textContent === k.dataset.key;
    k.textContent = shown ? "••••••••••••••••••••••••••••••••" : k.dataset.key;
    el.innerHTML = shown ? `${icon("eye")}Показать` : `${icon("eye-off")}Скрыть`;
  } else if (act === "copy-address") {
    navigator.clipboard.writeText($("#st-address").textContent).then(() => toast("Адрес скопирован", "ok"), () => toast("Не удалось скопировать адрес", "bad"));
  } else if (act === "stream-opt") {
    send("/api/stream", { [el.id.slice(3)]: el.checked });
  } else if (act === "quit") {
    modal(`
      <div class="modal-head"><div class="modal-icon bad">${icon("power", "i-lg")}</div>
        <div><h2 class="modal-title">Выйти из CaspianScreen?</h2>
          <p class="modal-text">Трансляция на доски остановится. Чтобы просто убрать окно, закройте его: программа останется в трее.</p></div></div>
      <div class="modal-foot"><button class="btn" data-close>Отмена</button>
        <button class="btn btn-danger-solid" id="go">Выйти</button></div>`,
      m => $("#go", m).addEventListener("click", async () => { if (await send("/api/quit", {})) window.close(); }));
  } else if (act === "copy-key") {
    navigator.clipboard.writeText($("#key").dataset.key).then(() => toast("Ключ скопирован", "ok"), () => toast("Не удалось скопировать ключ", "bad"));
  } else if (ACTS[act]) ACTS[act](el, ip, e); // группы, журнал, расписание, устройство (fleet.js)
});

document.addEventListener("keydown", e => {
  if (e.key === "Enter" && e.target.classList?.contains("device-card")) e.target.click();
  if (e.key === "Escape" && route().name === "device" && !$("#modal-root").children.length && e.target.tagName !== "INPUT") location.hash = "#/devices";
});

$("#search").addEventListener("input", e => { query = e.target.value.trim().toLowerCase(); update(); });
window.addEventListener("hashchange", render);

render();
poll();
thumbLoop();
