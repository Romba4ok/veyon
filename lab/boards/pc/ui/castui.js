"use strict";
// CaspianScreen: разделы «Транслировать» (Host показывает ПК на привязанных досках) и «Файлы» (ПК -> доска, история).
// Логика и проверки - на стороне программы (pc/cast.py, /api/cast/*, /api/share/*); здесь только вид и вызовы API.
// Все строки от досок (имя, модель, кабинет, ошибки) выводятся только через esc().

const CAST_PERMS = [["view", "Просмотр"], ["audio", "Звук"], ["control", "Управление"], ["files_get", "Файлы"]];
const fmtSize = b => b < 1024 ? `${b} Б` : b < 1048576 ? `${(b / 1024).toFixed(0)} КБ` : b < 1073741824 ? `${(b / 1048576).toFixed(1)} МБ` : `${(b / 1073741824).toFixed(2)} ГБ`;
const fmtDur = s => { s = Math.max(0, Math.round(s)); const h = Math.floor(s / 3600), m = Math.floor(s % 3600 / 60); return h ? `${h} ч ${m} мин` : m ? `${m} мин ${s % 60} с` : `${s} с`; };
const levelText = l => `${l.name}: до ${l.width} px, ${l.fps} к/с, до ${l.kbps / 1000} Мбит/с`;

let cast = null;            // последний ответ /api/cast
const castSel = new Set();  // выбранные доски (раздел «Транслировать»)
let castFirst = true;       // выбор ещё не восстановлен из сохранённого
let castLock = false;

// ---------- одна строка доски (общая для двух разделов) ----------

function devRowHtml(d, checked, ok, reason, act, now) {
  const status = d.blocked ? '<span class="badge warn">Заблокирована</span>' : d.online ? '<span class="badge ok">Онлайн</span>' : '<span class="badge off">Офлайн</span>';
  const res = cast?.results?.[d.dev_id];
  return `<label class="cs-dev ${checked ? "on" : ""} ${ok ? "" : "dis"}" data-dev="${esc(d.dev_id)}">
    <input type="checkbox" data-act="${act}" ${checked && ok ? "checked" : ""} ${ok ? "" : "disabled"} aria-label="Выбрать ${esc(d.name)}">
    <div class="cs-main"><div class="cs-name" title="${esc(d.name)}">${esc(d.name)}</div>
      <div class="cs-sub">${d.room ? `Кабинет ${esc(d.room)} · ` : ""}${esc(d.model || "модель не указана")}</div></div>
    <div class="cs-meta"><span>IP ${esc(d.ip || "—")}</span><span>Активность: ${esc(ago(now, d.last_seen))}</span></div>
    <div class="cs-badges">${status}${d.viewing ? '<span class="badge ok">Смотрит</span>' : ""}</div>
    <div class="cs-perms">${CAST_PERMS.map(([p, l]) => `<span class="cs-perm ${d.perms.includes(p) ? "on" : ""}">${l}</span>`).join("")}</div>
    ${reason ? `<div class="cs-note">${esc(reason)}</div>` : ""}
    ${act === "cs-sel" && res && !res.ok ? `<div class="cs-note bad">${icon("triangle-alert", "i-sm")}${esc(res.error)}</div>` : ""}
  </label>`;
}

function fillList(box, items, html, key) {
  // обновляем только изменившиеся карточки: чекбокс под курсором и фокус не сбрасываются
  const seen = new Set();
  items.forEach((it, i) => {
    const k = key(it);
    seen.add(k);
    let el = [...box.children].find(c => c.dataset.k === k);
    if (!el) { el = document.createElement("div"); el.dataset.k = k; el.className = "cs-item"; }
    const h = html(it);
    if (el._h !== h) { el._h = h; el.innerHTML = h; }
    if (box.children[i] !== el) box.insertBefore(el, box.children[i] || null);
  });
  [...box.children].forEach(c => { if (!seen.has(c.dataset.k)) c.remove(); });
}

// ---------- «Транслировать» ----------

function renderCast(view) {
  castFirst = true;
  view.innerHTML = `
    <div class="page-head">
      <div><h1 class="page-title">Транслировать</h1>
        <p class="page-sub">Показать экран этого ПК на выбранных досках. Доски должны быть привязаны</p></div>
      <button class="btn btn-primary btn-lg" id="cs-start" data-act="cs-start">${icon("cast")}Начать трансляцию</button>
    </div>
    <div id="cs-body"></div>`;
  updateCast(true);
}

async function updateCast(force) {
  const body = $("#cs-body");
  if (!body || (castLock && !force)) return;
  castLock = true;
  try { cast = await api("/api/cast"); } catch (e) {
    cast = null;
    body.innerHTML = emptyHtml("wifi-off", "Не удалось загрузить данные", esc(e.message), `<button class="btn" data-act="retry">${icon("rotate-cw")}Повторить</button>`, "bad");
    return;
  } finally { castLock = false; }
  if (!$("#cs-body")) return; // пока ждали, ушли в другой раздел
  if (!cast.available) {
    body.innerHTML = emptyHtml("info", "Доступно в основной программе", "Трансляция на доски работает в CaspianScreen.exe. Окно, открытое отдельно (python admin.py), её не содержит.", "", "neutral");
    $("#cs-start").disabled = true;
    return;
  }
  if (!$("#cs-active")) buildCast(body);
  if (castFirst) { castFirst = false; cast.prefs.dev_ids.forEach(d => castSel.add(d)); syncPrefs(true); loadCastSources(); }
  else syncPrefs(false);
  drawActive();
  drawSource();
  drawDevices();
}

function buildCast(body) {
  body.innerHTML = `
    <div class="panel" id="cs-active" hidden></div>
    <div class="panel"><div class="panel-body">
      <h2 class="panel-title">1. Источник</h2>
      <p class="panel-text" id="cs-src-now">—</p>
      <div class="cs-mons" id="cs-mons"></div>
      <p class="hint" style="margin-top:8px">Область экрана - в разделе «Трансляция». Смена источника на ходу переподключает доски на пару секунд.</p>
    </div></div>
    <div class="panel"><div class="panel-body">
      <div class="cs-head"><h2 class="panel-title">2. Доски назначения</h2><span class="count" id="cs-count"></span>
        <div class="cs-tools"><button class="btn btn-sm" data-act="cs-all">Выбрать все в сети</button><button class="btn btn-sm" data-act="cs-none">Снять выбор</button></div></div>
      <p class="panel-text">Только привязанные доски. Чтобы добавить новую, откройте «Привязанные устройства».</p>
      <div class="cs-list" id="cs-devs"></div>
    </div></div>
    <div class="panel"><div class="panel-body">
      <h2 class="panel-title">3. Параметры</h2>
      <div class="cs-opts">
        <div><label class="label" for="cs-q">Качество</label>
          <select class="input" id="cs-q" data-opt="quality"><option value="auto">Авто (подстраивается под сеть)</option>
            ${cast.stream.levels.map((l, i) => `<option value="${i}">${esc(levelText(l))}</option>`).join("")}</select>
          <p class="hint" id="cs-q-hint"></p></div>
        <div class="cs-checks">
          <label class="check"><input type="checkbox" id="cs-sound" data-opt="sound"><span>Передавать звук<span class="hint">Выключено - доски получают только картинку, колонки ПК не глушатся.</span></span></label>
          <label class="check"><input type="checkbox" id="cs-cursor" data-opt="cursor"><span>Показывать курсор мыши<span class="hint">Курсор ПК попадает в трансляцию.</span></span></label>
          <label class="check"><input type="checkbox" id="cs-control" data-opt="control"><span>Разрешить управление этим ПК<span class="hint">Выбранные доски смогут двигать мышью и печатать на этом ПК, пока идёт трансляция. Право выдаётся только на время показа.</span></span></label>
          <label class="check"><input type="checkbox" id="cs-remember" data-opt="remember"><span>Запоминать параметры<span class="hint">Выбранные доски, качество, звук и курсор сохраняются и возвращаются при следующем запуске.</span></span></label>
        </div>
      </div>
      <p class="hint" style="margin-top:12px">Качество, звук и курсор относятся ко всей трансляции: поток один на все доски.</p>
    </div></div>`;
}

function syncPrefs(all) {
  const p = cast.prefs, set = (id, v) => { const n = $(id); if (n && document.activeElement !== n && n.checked !== v) n.checked = v; };
  const q = $("#cs-q");
  if (q && document.activeElement !== q) q.value = String(p.quality);
  set("#cs-sound", p.sound); set("#cs-cursor", p.cursor); set("#cs-control", p.control); set("#cs-remember", p.remember);
  const l = cast.stream.levels[cast.stream.level];
  $("#cs-q-hint").textContent = p.quality === "auto" ? `Сейчас: ${levelText(l)}. Слабая сеть - качество снижается само, хорошая - поднимается.` : "Качество не меняется само, даже если сеть не тянет.";
}

function drawSource() {
  const st = cast.stream;
  $("#cs-src-now").textContent = `Сейчас: ${st.source_label}`;
  document.querySelectorAll("#cs-mons [data-i]").forEach(c => c.classList.toggle("on", srcCur()?.mode === "monitor" && srcCur().monitor === +c.dataset.i));
  const w = $("#cs-wincard");
  if (w) w.classList.toggle("on", srcCur()?.mode === "window");
}

let castSrc = null;
const srcCur = () => cast?.stream.source;
const thumbUrls = [];

async function loadCastSources() {
  const box = $("#cs-mons");
  if (!box) return;
  try { castSrc = await api("/api/sources"); } catch (e) { box.innerHTML = `<div class="banner bad">${icon("triangle-alert")}<div>${esc(e.message)}</div></div>`; return; }
  box.innerHTML = castSrc.monitors.map((m, i) => `
    <button type="button" class="cs-mon" data-act="cs-mon" data-i="${i}">
      <span class="cs-thumb"><img alt="" hidden>${icon("monitor-smartphone", "i-lg")}</span>
      <span class="cs-mon-label">${esc(m.label)}</span></button>`).join("") + `
    <div class="cs-mon cs-win" id="cs-wincard">
      <span class="cs-thumb">${icon("app-window", "i-lg")}</span>
      <span class="cs-mon-label">Отдельное окно</span>
      <div class="input-row"><select class="input" id="cs-win" data-opt="window" aria-label="Окно для трансляции">
        ${castSrc.windows.map(t => `<option value="${esc(t)}">${esc(t)}</option>`).join("") || '<option value="">Нет открытых окон</option>'}</select>
        <button type="button" class="icon-btn" data-act="cs-winrefresh" aria-label="Обновить список окон и миниатюры">${icon("rotate-cw", "i-sm")}</button></div></div>`;
  const cur = castSrc.source;
  if (cur.window && cur.mode === "window") {
    const sel = $("#cs-win");
    if (![...sel.options].some(o => o.value === cur.window)) sel.insertAdjacentHTML("afterbegin", `<option value="${esc(cur.window)}">${esc(cur.window)}</option>`);
    sel.value = cur.window;
  }
  drawSource();
  // миниатюры: один снимок каждого монитора; не получился - остаётся значок, без заглушек
  thumbUrls.splice(0).forEach(u => URL.revokeObjectURL(u));
  castSrc.monitors.forEach(async (_, i) => {
    try {
      const url = URL.createObjectURL(await api(`/api/cast/thumb?m=${i}`));
      thumbUrls.push(url);
      const img = $(`#cs-mons [data-i="${i}"] img`);
      if (img) { img.src = url; img.hidden = false; img.nextElementSibling?.remove(); }
    } catch { /* миниатюры нет: показываем значок */ }
  });
}

function drawDevices() {
  const list = cast.devices, box = $("#cs-devs");
  const now = cast.now;
  [...castSel].forEach(d => { if (!list.some(x => x.dev_id === d)) castSel.delete(d); }); // привязку отозвали
  if (!list.length) {
    box.className = "cs-list";
    box.innerHTML = emptyHtml("link", "Нет привязанных досок", "Привяжите доску в разделе «Привязанные устройства»: без привязки трансляция недоступна.",
      `<a class="btn btn-primary" href="#/host">${icon("link")}Привязанные устройства</a>`);
    $("#cs-count").textContent = "";
  } else {
    if (box.querySelector(".empty")) box.innerHTML = "";
    fillList(box, list, d => devRowHtml(d, castSel.has(d.dev_id), d.selectable, d.selectable ? "" : d.reason, "cs-sel", now), d => d.dev_id);
    $("#cs-count").textContent = `Выбрано ${[...castSel].filter(id => list.find(x => x.dev_id === id)?.selectable).length} из ${list.filter(d => d.selectable).length} доступных`;
  }
  const n = [...castSel].filter(id => list.find(x => x.dev_id === id)?.selectable).length, btn = $("#cs-start");
  const live = cast.active.length > 0;
  btn.disabled = !n;
  btn.innerHTML = `${icon("cast")}${live ? "Добавить выбранные доски" : "Начать трансляцию"}`;
}

function drawActive() {
  const box = $("#cs-active"), a = cast.active, st = cast.stream;
  box.hidden = !a.length;
  if (!a.length) { box._h = ""; return; }
  const now = cast.now, lv = st.levels[st.level];
  const live = a.filter(x => x.state === "live").length;
  const html = `<div class="panel-body">
    <div class="cs-head"><h2 class="panel-title">Идёт трансляция</h2>
      ${st.paused ? '<span class="badge warn">Приостановлена</span>' : '<span class="badge ok">В эфире</span>'}
      <div class="cs-tools">
        <button class="btn" data-act="cs-pause" data-on="${st.paused ? 0 : 1}">${icon(st.paused ? "play" : "pause")}${st.paused ? "Продолжить" : "Приостановить"}</button>
        <button class="btn" data-act="cs-add">${icon("plus")}Добавить доску</button>
        <button class="btn btn-danger" data-act="cs-stop-all">${icon("square")}Завершить трансляцию</button></div></div>
    ${st.paused ? `<div class="banner warn" style="margin:12px 0 0">${icon("pause")}<div>Трансляция приостановлена: ПК ничего не отправляет на доски (ни картинку, ни звук).</div></div>` : ""}
    <dl class="hd-info">${[["Досок в эфире", `${live}${a.length > live ? ` (подключаются: ${a.length - live})` : ""}`], ["Источник", st.source_label],
      ["Уровень качества", `${levelText(lv)}${st.fixed == null ? " (авто)" : " (вручную)"}`], ["Звук", st.sound ? "передаётся" : "выключен"]]
      .map(([k, v]) => `<div><dt>${k}</dt><dd title="${esc(v)}">${esc(v)}</dd></div>`).join("")}</dl>
    <div class="cs-table"><table class="table"><thead><tr><th>Доска</th><th>Состояние</th><th>Длительность</th><th>Битрейт</th><th>Права</th><th></th></tr></thead><tbody>
      ${a.map(x => `<tr data-dev="${esc(x.dev_id)}" style="cursor:default"><td class="name">${esc(x.name)}${x.room ? `<div class="cs-sub">Кабинет ${esc(x.room)}</div>` : ""}</td>
        <td>${x.state === "live" ? (st.paused ? '<span class="badge warn">Пауза</span>' : '<span class="badge ok">В эфире</span>') : '<span class="badge warn">Подключается…</span>'}${x.via === "board" ? '<div class="cs-sub">подключилась сама</div>' : ""}</td>
        <td><span data-dur="${esc(x.dev_id)}"></span></td>
        <td><span data-kb="${esc(x.dev_id)}"></span></td>
        <td class="cs-sub">${x.audio && st.sound ? "звук" : "без звука"}${x.control ? ", управление" + (x.temp_control ? " (на время показа)" : "") : ""}</td>
        <td style="text-align:right"><button class="btn btn-sm btn-danger" data-act="cs-stop-one">${icon("power", "i-sm")}Отключить</button></td></tr>`).join("")}
    </tbody></table></div>
    <p class="hint" style="margin-top:8px">Битрейт - реально отправлено доске за последние секунды. Потолок уровня качества - в строке «Уровень качества».</p></div>`;
  if (box._h !== html) { box._h = html; box.innerHTML = html; }
  // длительность и битрейт меняются каждую секунду: обновляем только текст, чтобы щелчок по кнопке не терялся при перерисовке
  a.forEach(x => {
    const d = box.querySelector(`[data-dur="${CSS.escape(x.dev_id)}"]`), k = box.querySelector(`[data-kb="${CSS.escape(x.dev_id)}"]`);
    if (d) d.textContent = x.state === "live" ? fmtDur(now - x.since) : "—";
    if (k) k.textContent = x.state === "live" && !st.paused ? `${x.kbps} кбит/с` : "—";
  });
}

async function castOpt(body) {
  try { await api("/api/cast/options", body); } catch (e) { toast(e.message, "bad"); }
  updateCast(true);
}

async function castStart() {
  const ids = [...castSel].filter(id => cast.devices.find(x => x.dev_id === id)?.selectable);
  if (!ids.length) { toast("Выберите хотя бы одну доску", "bad"); return; }
  const btn = $("#cs-start");
  btn.disabled = true;
  btn.innerHTML = `<span class="spinner"></span>Отправляю…`;
  try {
    const r = await api("/api/cast/start", { dev_ids: ids, control: $("#cs-control").checked });
    const ok = r.results.filter(x => x.ok), bad = r.results.filter(x => !x.ok);
    bad.slice(0, 3).forEach(x => toast(`${x.name || "Доска"}: ${x.error}`, "bad"));
    if (ok.length) toast(ok.length === 1 ? `Команда отправлена доске «${ok[0].name}». Она подключается…` : `Команда отправлена ${ok.length} доскам. Они подключаются…`, "ok");
  } catch (e) { toast(e.message, "bad"); }
  updateCast(true);
}

function stopDialog(devId, name) {
  const all = !devId;
  modal(`
    <div class="modal-head"><div class="modal-icon bad">${icon("square", "i-lg")}</div>
      <div><h2 class="modal-title">${all ? "Завершить трансляцию?" : `Отключить «${esc(name)}»?`}</h2>
        <p class="modal-text">${all ? "Всем доскам уйдёт команда остановки, соединения закроются. Выданное на время показа право управления снимется." : "Доске уйдёт команда остановки, соединение закроется."}</p></div></div>
    <div class="modal-foot"><button class="btn" data-close>Отмена</button><button class="btn btn-danger-solid" id="go">${all ? "Завершить" : "Отключить"}</button></div>`,
    (m, close) => $("#go", m).addEventListener("click", async e => {
      e.currentTarget.disabled = true;
      try {
        const r = await api("/api/cast/stop", devId ? { dev_id: devId } : {});
        r.results.filter(x => !x.ok).slice(0, 3).forEach(x => toast(`${x.name || "Доска"}: ${x.error}`, "bad"));
        toast(all ? "Трансляция завершена" : "Доска отключена", "ok");
      } catch (x) { toast(x.message, "bad"); }
      close(); updateCast(true);
    }));
}

// ---------- «Файлы» ----------

let share = null, staged = [], shareBusy = false;
const shareSel = new Set();

function renderFiles(view) {
  staged = [];
  view.innerHTML = `
    <div class="page-head">
      <div><h1 class="page-title">Файлы</h1>
        <p class="page-sub">Отправка файлов с этого ПК на доски и история передач</p></div>
      <button class="btn btn-lg" data-act="fs-open">${icon("folder-open")}Папка «Получено»</button>
    </div>
    <div id="fs-body"></div>`;
  updateFiles(true);
}

async function updateFiles(force) {
  const body = $("#fs-body");
  if (!body || (shareBusy && !force)) return;
  shareBusy = true;
  try { [share, cast] = await Promise.all([api("/api/share"), api("/api/cast")]); } catch (e) {
    share = null;
    body.innerHTML = emptyHtml("wifi-off", "Не удалось загрузить данные", esc(e.message), `<button class="btn" data-act="retry">${icon("rotate-cw")}Повторить</button>`, "bad");
    return;
  } finally { shareBusy = false; }
  if (!$("#fs-body")) return;
  if (!share.available) {
    body.innerHTML = emptyHtml("info", "Доступно в основной программе", "Передача файлов работает в CaspianScreen.exe.", "", "neutral");
    return;
  }
  if (!$("#fs-send")) body.innerHTML = `
    <div class="panel"><div class="panel-body">
      <h2 class="panel-title">Отправить на доски</h2>
      <p class="panel-text">Отправляются только файлы, которые вы выбрали сами. Доска сохранит их в папку приложения «CaspianShare».</p>
      <div class="panel-row"><button class="btn btn-primary" data-act="fs-pick" id="fs-pick">${icon("plus")}Выбрать файлы…</button>
        <span class="hint" id="fs-limit"></span></div>
      <div id="fs-staged" class="cs-files"></div>
      <div class="cs-head" style="margin-top:20px"><h3 class="panel-title" style="font-size:14px">Доски</h3><span class="count" id="fs-count"></span>
        <div class="cs-tools"><button class="btn btn-sm" data-act="fs-all">Выбрать все в сети</button><button class="btn btn-sm" data-act="fs-none">Снять выбор</button></div></div>
      <div class="cs-list" id="fs-devs" style="margin-top:8px"></div>
      <div class="panel-row"><button class="btn btn-primary btn-lg" id="fs-send" data-act="fs-send">${icon("send")}Отправить</button></div>
    </div></div>
    <div class="panel" id="fs-queue" hidden></div>
    <div class="panel"><div class="panel-body"><h2 class="panel-title">История</h2><div id="fs-hist" style="margin-top:12px"></div></div></div>`;
  drawFiles();
}

const canGet = d => d.online && !d.blocked && d.perms.includes("files_get");

function drawFiles() {
  const now = cast.now, devs = cast.devices;
  [...shareSel].forEach(id => { if (!devs.find(d => d.dev_id === id && canGet(d))) shareSel.delete(id); });
  $("#fs-limit").textContent = share.limited ? `Сейчас идёт трансляция: скорость отправки ограничена до ${(share.limit / 1e6).toFixed(1)} МБ/с, чтобы не ронять картинку.` : "";
  const sg = $("#fs-staged"), sh = staged.map(f => `<div class="cs-file" data-token="${esc(f.token)}">${icon("file", "i-sm")}<span class="cs-fname" title="${esc(f.name)}">${esc(f.name)}</span>
    <span class="cs-sub">${fmtSize(f.size)}</span><button class="icon-btn" data-act="fs-unpick" aria-label="Убрать ${esc(f.name)}">${icon("x", "i-sm")}</button></div>`).join("");
  if (sg._h !== sh) { sg._h = sh; sg.innerHTML = sh; }
  const box = $("#fs-devs");
  if (!devs.length) box.innerHTML = emptyHtml("link", "Нет привязанных досок", "Привяжите доску в разделе «Привязанные устройства».", "");
  else {
    if (box.querySelector(".empty")) box.innerHTML = "";
    fillList(box, devs, d => devRowHtml(d, shareSel.has(d.dev_id), canGet(d),
      canGet(d) ? "" : d.blocked ? "Заблокирована" : !d.online ? "Нет в сети" : "Выключено право «Получение файлов» (раздел «Привязанные устройства»)", "fs-sel", now), d => d.dev_id);
  }
  const n = shareSel.size;
  $("#fs-count").textContent = `Выбрано ${n} из ${devs.filter(canGet).length} доступных`;
  $("#fs-send").disabled = !(n && staged.length);
  const q = $("#fs-queue"), jobs = share.jobs;
  q.hidden = !jobs.length;
  const qh = jobs.length ? `<div class="panel-body"><div class="cs-head"><h2 class="panel-title">Очередь</h2><span class="count">${jobs.length}</span>
    <div class="cs-tools"><button class="btn btn-sm btn-danger" data-act="fs-cancel-all">Отменить всё</button></div></div>
    ${jobs.map(j => { const pct = j.size ? Math.min(100, Math.round(j.done * 100 / j.size)) : 0;
      const st = { queued: "В очереди", hashing: "Подготовка…", sending: `${pct}% · ${fmtSize(j.done)} из ${fmtSize(j.size)}` }[j.status];
      return `<div class="cs-job" data-job="${j.id}"><div class="cs-job-top"><span class="cs-fname" title="${esc(j.name)}">${esc(j.name)}</span>
        <span class="cs-sub">→ ${esc(j.board)}</span><span class="cs-sub" style="margin-left:auto">${esc(st)}</span>
        <button class="icon-btn" data-act="fs-cancel" aria-label="Отменить передачу ${esc(j.name)}">${icon("x", "i-sm")}</button></div>
        <div class="cs-bar"><i style="width:${j.status === "sending" ? pct : 0}%"></i></div></div>`; }).join("")}</div>` : "";
  if (q._h !== qh) { q._h = qh; q.innerHTML = qh; }
  const hist = $("#fs-hist");
  const hh = share.history.length ? `<table class="table"><thead><tr><th>Время</th><th>Направление</th><th>Файл</th><th>Размер</th><th>Доска</th><th>Статус</th></tr></thead><tbody>
    ${share.history.map(h => `<tr style="cursor:default"><td class="muted">${esc(fmtClock(h.t))}</td><td>${h.dir === "in" ? "Доска → ПК" : "ПК → доска"}</td>
      <td class="name" title="${esc(h.name)}">${esc(h.name)}</td><td>${fmtSize(h.size)}</td><td>${esc(h.board)}</td>
      <td>${h.status === "done" ? `<span class="badge ok">${h.dir === "in" ? "Получен" : "Отправлен"}</span>` : h.status === "cancelled" ? '<span class="badge off">Отменён</span>'
        : `<span class="badge warn">Ошибка</span><div class="cs-sub">${esc(h.error)}</div>`}</td></tr>`).join("")}</tbody></table>`
    : emptyHtml("send", "Передач пока не было", "Здесь появятся отправленные и полученные файлы.", "", "neutral");
  if (hist._h !== hh) { hist._h = hh; hist.innerHTML = hh; }
}

async function filePick(btn) {
  btn.disabled = true;
  try {
    const r = await api("/api/share/pick", {}); // диалог открывается на самом ПК; ответ приходит после закрытия
    staged.push(...r.files);
  } catch (e) { toast(e.message, "bad"); }
  btn.disabled = false;
  updateFiles(true);
}

async function fileSend() {
  const btn = $("#fs-send");
  btn.disabled = true;
  try {
    const r = await api("/api/share/send", { tokens: staged.map(f => f.token), dev_ids: [...shareSel] });
    r.skipped.slice(0, 3).forEach(x => toast(`${x.name || "Доска"}: ${x.error}`, "bad"));
    if (r.queued) { toast(`В очереди: ${r.queued}`, "ok"); staged = []; }
  } catch (e) { toast(e.message, "bad"); }
  updateFiles(true);
}

// ---------- действия ----------

Object.assign(ACTS, {
  "cs-sel": el => {
    const id = el.closest("[data-dev]").dataset.dev;
    el.checked ? castSel.add(id) : castSel.delete(id);
    castOpt({ dev_ids: [...castSel] });
    if (cast) drawDevices();
  },
  "cs-all": () => { cast.devices.filter(d => d.selectable).forEach(d => castSel.add(d.dev_id)); castOpt({ dev_ids: [...castSel] }); drawDevices(); },
  "cs-none": () => { castSel.clear(); castOpt({ dev_ids: [] }); drawDevices(); },
  "cs-start": () => castStart(),
  "cs-add": () => $("#cs-devs")?.scrollIntoView({ behavior: "smooth", block: "center" }),
  "cs-pause": el => castOpt({ paused: el.dataset.on === "1" }),
  "cs-stop-all": () => stopDialog(""),
  "cs-stop-one": el => { const x = cast.active.find(a => a.dev_id === el.closest("[data-dev]").dataset.dev); if (x) stopDialog(x.dev_id, x.name); },
  "cs-mon": async el => { if (await send("/api/stream", { source: { mode: "monitor", monitor: +el.dataset.i } }, "Источник изменён")) updateCast(true); },
  "cs-winrefresh": () => loadCastSources(),
  "fs-pick": el => filePick(el.closest("button")),
  "fs-unpick": el => {
    const t = el.closest("[data-token]").dataset.token;
    staged = staged.filter(f => f.token !== t);
    api("/api/share/unpick", { token: t }).catch(() => {});
    drawFiles();
  },
  "fs-sel": el => { const id = el.closest("[data-dev]").dataset.dev; el.checked ? shareSel.add(id) : shareSel.delete(id); drawFiles(); },
  "fs-all": () => { cast.devices.filter(canGet).forEach(d => shareSel.add(d.dev_id)); drawFiles(); },
  "fs-none": () => { shareSel.clear(); drawFiles(); },
  "fs-send": () => fileSend(),
  "fs-cancel": el => send("/api/share/cancel", { id: +el.closest("[data-job]").dataset.job }).then(() => updateFiles(true)),
  "fs-cancel-all": () => send("/api/share/cancel", {}).then(() => updateFiles(true)),
  "fs-open": () => send("/api/share/open", {}),
});

// выпадающие списки и флажки параметров: меняются сразу
document.addEventListener("change", e => {
  const el = e.target.closest("[data-opt]");
  if (!el || !cast) return;
  const k = el.dataset.opt;
  if (k === "window") {
    if (el.value) send("/api/stream", { source: { mode: "window", window: el.value } }, "Источник изменён").then(() => updateCast(true));
  } else if (k === "quality") castOpt({ quality: el.value === "auto" ? "auto" : +el.value });
  else castOpt({ [k]: el.checked });
});
