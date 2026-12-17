"use strict";
// CaspianScreen: раздел «Привязанные устройства» (Host: pc/host.py через /api/host/*) и плашка активного управления.
// Все данные от досок (имя, модель, версия) выводятся только через esc(). Права и операции проверяет Host, здесь - вызовы API.

const PERM_LABELS = {
  view: ["Просмотр экрана", "Смотреть трансляцию этого ПК"],
  audio: ["Звук", "Слышать звук трансляции"],
  control: ["Управление компьютером", "Двигать мышью и печатать на этом ПК"],
  files_get: ["Получение файлов", "Доска забирает файлы с этого ПК"],
  files_put: ["Отправка файлов", "Доска присылает файлы на этот ПК"],
  clipboard: ["Буфер обмена", "Обмен текстом через буфер"],
  autoconnect: ["Автоподключение", "Доска подключается к этому ПК сама"],
  reverse: ["Обратная трансляция", "Доска показывает свой экран на этом ПК"],
};
const TEMP_HOURS = [1, 2, 4, 8, 24];
let host = null; // последний ответ /api/host (раздел «Привязанные устройства»)

const ago = (now, t) => t ? seenText(Math.max(0, Math.round(now - t))) : "—";
const fmtDate = t => t ? new Date(t * 1000).toLocaleString("ru-RU", { day: "2-digit", month: "2-digit", year: "numeric", hour: "2-digit", minute: "2-digit" }) : "—";
const fmtClock = t => new Date(t * 1000).toLocaleString("ru-RU", { day: "2-digit", month: "2-digit", hour: "2-digit", minute: "2-digit" });

// ---------- плашка «управляет этим компьютером» (в любом разделе) ----------

function updateControlBar() {
  const bar = $("#ctl-bar"), c = data?.control;
  bar.hidden = !c;
  if (!c) return;
  $("#ctl-name").textContent = c.name;
}

// ---------- раздел ----------

function renderHost(view) {
  host = null;
  view.innerHTML = `
    <div class="page-head">
      <div><h1 class="page-title">Привязанные устройства</h1>
        <p class="page-sub">Доски, которым разрешено смотреть этот ПК. Права каждой доски задаёте здесь</p></div>
      <button class="btn btn-primary btn-lg" data-act="h-add">${icon("plus")}Добавить устройство</button>
    </div>
    <div id="hd-list"></div>`;
  updateHost();
}

let hostBusy = false;
async function updateHost(force) {
  const box = $("#hd-list");
  if (!box || (hostBusy && !force)) return;
  hostBusy = true;
  try { host = await api("/api/host"); } catch (e) {
    host = null;
    box.innerHTML = emptyHtml("wifi-off", "Не удалось загрузить список", esc(e.message),
      `<button class="btn" data-act="retry">${icon("rotate-cw")}Повторить</button>`, "bad");
    return;
  } finally { hostBusy = false; }
  if (!$("#hd-list")) return; // пока ждали, ушли в другой раздел
  if (!host.available) {
    box.innerHTML = emptyHtml("info", "Доступно в основной программе", "Привязка устройств работает в CaspianScreen.exe вместе с трансляцией. Окно, открытое отдельно (python admin.py), её не содержит.", "", "neutral");
    $(".page-head .btn").disabled = true;
    return;
  }
  if (!host.devices.length) {
    box.innerHTML = emptyHtml("link", "Пока нет привязанных устройств",
      "Нажмите «Добавить устройство»: появится код. На доске откройте CaspianScreen → «Добавить компьютер» и введите его. Без привязки доска не получит ни экран, ни звук.",
      `<button class="btn btn-primary" data-act="h-add">${icon("plus")}Добавить устройство</button>`);
    return;
  }
  let list = $(".hd-list", box);
  if (!list) { box.innerHTML = '<div class="hd-list"></div>'; list = $(".hd-list", box); }
  const seen = new Set();
  host.devices.forEach((d, i) => {
    seen.add(d.dev_id);
    let el = list.querySelector(`[data-dev="${CSS.escape(d.dev_id)}"]`);
    if (!el) { el = document.createElement("article"); el.className = "panel hd-card"; el.dataset.dev = d.dev_id; }
    const html = hostCardHtml(d);
    if (el._h !== html) { el._h = html; el.innerHTML = html; }
    if (list.children[i] !== el) list.insertBefore(el, list.children[i] || null);
  });
  [...list.children].forEach(el => { if (!seen.has(el.dataset.dev)) el.remove(); });
}

function hostCardHtml(d) {
  const now = host.now, blocked = d.blocked;
  const status = blocked ? '<span class="badge warn">Заблокирована</span>'
    : d.online ? '<span class="badge ok">Онлайн</span>' : '<span class="badge off">Офлайн</span>';
  const temp = d.temp || d.expires ? `<span class="badge warn">Временная${d.expires ? ` до ${esc(fmtClock(d.expires))}` : ""}</span>` : "";
  const info = [["Модель", d.model || "—"], ["ID", d.dev_id], ["IP", d.last_ip || "—"], ["Привязана", fmtDate(d.created)],
    ["Последняя активность", ago(now, d.last_seen)], ["Версия приложения", d.app || "—"]];
  return `
    <div class="hd-head">
      <div class="hd-name"><h3 class="hd-title" title="${esc(d.name)}">${esc(d.name)}</h3>
        <span class="hd-room">${d.room ? `Кабинет: ${esc(d.room)}` : "Кабинет не указан"}</span></div>
      <button class="icon-btn" data-act="h-rename" aria-label="Переименовать ${esc(d.name)}" title="Название и кабинет">${icon("pencil", "i-sm")}</button>
      <div class="hd-badges">${status}${temp}</div>
    </div>
    <dl class="hd-info">${info.map(([k, v]) => `<div><dt>${k}</dt><dd title="${esc(v)}">${esc(v)}</dd></div>`).join("")}</dl>
    <div class="hd-perms">${host.perms.map(p => { const [label, hint] = PERM_LABELS[p] || [p, ""];
      return `<label class="hd-perm"><span class="switch"><input type="checkbox" data-act="h-perm" data-perm="${esc(p)}" ${d.perms.includes(p) ? "checked" : ""}><span></span></span>
        <span class="hd-perm-text">${esc(label)}<span class="hint">${esc(hint)}</span></span></label>`; }).join("")}</div>
    <div class="hd-actions">
      <button class="btn" data-act="h-block" data-on="${blocked ? 0 : 1}">${icon("shield-check")}${blocked ? "Разблокировать" : "Временно заблокировать"}</button>
      <button class="btn" data-act="h-kick" ${d.online ? "" : "disabled"}>${icon("power")}Отключить сейчас</button>
      <button class="btn btn-danger" data-act="h-remove">${icon("trash-2")}Отозвать доверие</button>
    </div>`;
}

function hostDevOf(el) { return host?.devices.find(d => d.dev_id === el.closest("[data-dev]")?.dataset.dev); }

async function hostDo(path, body, okText) {
  const ok = await send(path, body, okText);
  updateHost(true);
  return ok;
}

function renameDialog(d) {
  modal(`
    <div class="modal-head"><div class="modal-icon">${icon("tag", "i-lg")}</div>
      <div><h2 class="modal-title">Название и кабинет</h2>
        <p class="modal-text">Подписи для людей. Устройство они не меняют и права не дают.</p></div>
      <button class="icon-btn modal-close" data-close aria-label="Закрыть">${icon("x", "i-sm")}</button></div>
    <div class="modal-body">
      <label class="label" for="h-name">Название</label>
      <input class="input" id="h-name" maxlength="60" value="${esc(d.name)}" autofocus>
      <label class="label" for="h-room">Кабинет</label>
      <input class="input" id="h-room" maxlength="30" value="${esc(d.room || "")}" placeholder="Например: 605"></div>
    <div class="modal-foot"><button class="btn" data-close>Отмена</button><button class="btn btn-primary" id="go">Сохранить</button></div>`,
    (m, close) => {
      const save = async () => { if (await hostDo("/api/host/rename", { dev_id: d.dev_id, name: $("#h-name", m).value, room: $("#h-room", m).value }, "Сохранено")) close(); };
      $("#go", m).addEventListener("click", save);
      m.querySelectorAll("input").forEach(i => i.addEventListener("keydown", e => e.key === "Enter" && save()));
    });
}

function removeDialog(d) {
  modal(`
    <div class="modal-head"><div class="modal-icon bad">${icon("trash-2", "i-lg")}</div>
      <div><h2 class="modal-title">Отозвать доверие «${esc(d.name)}»?</h2>
        <p class="modal-text">Привязка будет удалена, доска сразу потеряет доступ к экрану, звуку и управлению. Чтобы вернуть её, придётся привязать заново с кодом.</p></div></div>
    <div class="modal-foot"><button class="btn" data-close>Отмена</button><button class="btn btn-danger-solid" id="go">Отозвать</button></div>`,
    (m, close) => $("#go", m).addEventListener("click", async e => {
      e.currentTarget.disabled = true;
      if (await hostDo("/api/host/remove", { dev_id: d.dev_id }, "Привязка отозвана")) close(); else e.currentTarget.disabled = false;
    }));
}

// ---------- «Добавить устройство» ----------

const groupCode = c => `${c.slice(0, 3)} ${c.slice(3)}`;
const mmss = s => `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`;

function addDialog() {
  modal(`
    <div class="modal-head"><div class="modal-icon">${icon("plus", "i-lg")}</div>
      <div><h2 class="modal-title">Добавить устройство</h2>
        <p class="modal-text" id="pd-sub"></p></div>
      <button class="icon-btn modal-close" data-close aria-label="Закрыть">${icon("x", "i-sm")}</button></div>
    <div class="modal-body" id="pd-body"></div>
    <div class="modal-foot" id="pd-foot"></div>`,
    (m, close) => {
      let phase = "", pid = "", tempHours = null, decided = "";
      const body = $("#pd-body", m), foot = $("#pd-foot", m), sub = $("#pd-sub", m);
      const draw = (p, subText, bodyHtml, footHtml) => { if (phase !== p) { phase = p; sub.textContent = subText; body.innerHTML = bodyHtml; foot.innerHTML = footHtml; return true; } return false; };
      const err = t => { const n = $("#pd-err", m); if (n) n.innerHTML = t ? `<div class="banner bad" style="margin:0">${icon("triangle-alert")}<div>${esc(t)}</div></div>` : ""; };

      const setup = () => {
        draw("setup", "Привязка по коду: он подтверждает, что вы рядом с доской.", `
          <label class="check" style="margin:0"><input type="checkbox" id="pd-temp"><span>Временное устройство<span class="hint">Только просмотр и звук, привязка сама пропадёт через выбранное время.</span></span></label>
          <div id="pd-hours" hidden><label class="label" for="pd-n">Срок</label>
            <select class="input" id="pd-n">${TEMP_HOURS.map(h => `<option value="${h}">${h} ${plural(h, "час", "часа", "часов")}</option>`).join("")}</select></div>
          <div id="pd-err"></div>`,
          `<button class="btn" data-close>Отмена</button><button class="btn btn-primary" id="pd-go">Показать код</button>`);
        $("#pd-temp", m).onchange = e => { $("#pd-hours", m).hidden = !e.target.checked; };
        $("#pd-go", m).onclick = async e => {
          const t = $("#pd-temp", m).checked ? +$("#pd-n", m).value : null;
          e.currentTarget.disabled = true;
          try { await api("/api/host/pair/open", { temp_hours: t }); tempHours = t; tick(); }
          catch (x) { err(x.message); e.currentTarget.disabled = false; }
        };
        m.querySelectorAll("[data-close]").forEach(b => b.onclick = () => close());
      };

      const code = st => {
        const p = st.pairing;
        if (draw("code", "На доске откройте CaspianScreen → «Добавить компьютер» → введите код.", `
          <div class="pd-code" id="pd-code" aria-label="Код привязки"></div>
          <p class="pd-timer" id="pd-timer"></p>
          ${tempHours ? `<div class="banner info" style="margin:0">${icon("info")}<div>Временное устройство: только просмотр и звук, на ${tempHours} ${plural(tempHours, "час", "часа", "часов")}.</div></div>` : ""}
          <p class="hint">Код одноразовый. После ввода здесь появится запрос, и вы решите, привязывать ли доску.</p>`,
          `<button class="btn" id="pd-stop">Закрыть окно привязки</button>`)) {
          $("#pd-stop", m).onclick = async () => { await send("/api/host/pair/close", {}); close(); };
        }
        $("#pd-code", m).textContent = groupCode(p.code);
        $("#pd-timer", m).textContent = `Код действует ещё ${mmss(Math.max(0, Math.round(p.expires - st.now)))}`;
      };

      const pending = p => {
        pid = p.pair_id;
        if (!draw("pending:" + p.pair_id, "Устройство ввело верный код и просит привязку.", `
          ${p.replaces ? `<div class="banner warn" style="margin:0">${icon("triangle-alert")}<div>Заменяет доску «${esc(p.replaces.name)}»${p.replaces.ip ? ` (${esc(p.replaces.ip)})` : ""}: её прежний ключ и права будут сброшены.</div></div>` : ""}
          <div class="pd-sas" style="text-align:center"><div class="pd-code" id="pd-sas" aria-label="Код сверки">${esc(p.sas || "")}</div>
            <p class="hint">Код на доске должен совпадать</p></div>
          <dl class="hd-info pd-req">${[["Название", p.name], ["Модель", p.model || "—"], ["IP", p.ip], ["Версия приложения", p.app || "—"]]
            .map(([k, v]) => `<div><dt>${k}</dt><dd>${esc(v)}</dd></div>`).join("")}</dl>
          <div class="banner warn" style="margin:0">${icon("triangle-alert")}<div>Привязывайте, только если это ваша доска и вы сами ввели код.</div></div>
          <div id="pd-err"></div>`,
          `<button class="btn" id="pd-deny">Отклонить</button><button class="btn btn-primary" id="pd-ok">Привязать</button>`)) return;
        const decide = (what, text) => async e => {
          e.currentTarget.disabled = true;
          try { await api(`/api/host/pair/${what}`, { pair_id: pid }); decided = what; toast(text, what === "approve" ? "ok" : "info"); close(); updateHost(true); }
          catch (x) { err(x.message); }
        };
        $("#pd-ok", m).onclick = decide("approve", "Устройство привязано");
        $("#pd-deny", m).onclick = decide("deny", "Запрос отклонён");
      };

      const ended = () => draw("ended", "", `<div class="banner warn" style="margin:0">${icon("triangle-alert")}<div>Окно привязки закрыто: код истёк, превышено число неверных вводов или запрос не подтверждён вовремя.</div></div>`,
        `<button class="btn" data-close>Закрыть</button><button class="btn btn-primary" id="pd-again">Новый код</button>`) &&
        (m.querySelectorAll("[data-close]").forEach(b => b.onclick = () => close()),
         $("#pd-again", m).onclick = () => { phase = ""; setup(); });

      let first = true;
      const tick = async () => {
        let st;
        try { st = await api("/api/host"); } catch (x) { return; }
        if (!m.isConnected || !st.available) return;
        const p = st.pairing;
        if (p.pending) pending(p.pending);
        else if (p.open) code(st);
        else if (phase.startsWith("pending") || phase === "code") ended();
        else if (first) setup();
        first = false;
      };
      tick();
      const timer = setInterval(() => {
        if (!m.isConnected) { // закрыли окно (крестик, Esc, щелчок мимо): запрос отклоняем, код гасим
          clearInterval(timer);
          if (!decided) api(phase.startsWith("pending") ? "/api/host/pair/deny" : "/api/host/pair/close", phase.startsWith("pending") ? { pair_id: pid } : {}).catch(() => {});
          return;
        }
        if (phase !== "setup" && phase !== "ended") tick();
      }, 1000);
    });
}

Object.assign(ACTS, {
  "h-add": () => addDialog(),
  "h-rename": el => { const d = hostDevOf(el); if (d) renameDialog(d); },
  "h-remove": el => { const d = hostDevOf(el); if (d) removeDialog(d); },
  "h-block": el => { const d = hostDevOf(el); if (d) hostDo("/api/host/block", { dev_id: d.dev_id, on: el.dataset.on === "1" }, el.dataset.on === "1" ? "Устройство заблокировано" : "Устройство разблокировано"); },
  "h-kick": el => { const d = hostDevOf(el); if (d) hostDo("/api/host/kick", { dev_id: d.dev_id }, "Устройство отключено"); },
  "h-perm": el => {
    const d = hostDevOf(el);
    if (!d) return;
    const perms = [...el.closest(".hd-perms").querySelectorAll("input:checked")].map(i => i.dataset.perm);
    hostDo("/api/host/perms", { dev_id: d.dev_id, perms }, "Права сохранены");
  },
  "ctl-stop": () => send("/api/host/control/stop", {}, "Управление прекращено").then(() => { if (data) data.control = null; updateControlBar(); }),
});
