"""Парк досок на ПК админа: свои названия и группы, журнал событий, расписание.
Всё лежит JSON-файлами в %APPDATA%\\CaspianScreen рядом с ключом админа; доски об этом не знают."""
import json, os, re, secrets, threading, time

DIR = os.path.join(os.environ.get("APPDATA", "."), "CaspianScreen")
_lock = threading.Lock()


def _load(name, default):
    try:
        with open(os.path.join(DIR, name), encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def _save(name, data):
    os.makedirs(DIR, exist_ok=True)
    path = os.path.join(DIR, name)
    with open(path + ".tmp", "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=False)
    os.replace(path + ".tmp", path)  # целиком или никак: файл не бьётся, если программу убили посреди записи


# ---------- свои названия и группы ----------
# Ключ - постоянный id доски (ANDROID_ID из объявления); у старых версий приложения id нет, тогда - имя устройства.

_meta = _load("boards.json", {})


def meta(key):
    with _lock:
        return dict(_meta.get(key, {}))


def set_meta(key, alias, group):
    alias, group = str(alias).strip()[:40], str(group).strip()[:30]
    with _lock:
        if alias or group:
            _meta[key] = {"alias": alias, "group": group}
        else:
            _meta.pop(key, None)
        _save("boards.json", _meta)


def groups():
    with _lock:
        return sorted({m["group"] for m in _meta.values() if m.get("group")}, key=str.lower)


# ---------- журнал ----------

JOURNAL_MAX = 1000
_journal = _load("journal.json", [])


def log(kind, text, ip=""):
    """kind: add, off, on, warn, ok, cmd, schedule, key, pair - для значка и фильтра в окне."""
    e = {"t": time.time(), "kind": kind, "text": text, "ip": ip}
    with _lock:
        _journal.append(e)
        del _journal[:-JOURNAL_MAX]
        _save("journal.json", _journal)
    return e


def journal(since=0.0, limit=300):
    """Новые сверху."""
    with _lock:
        return [e for e in reversed(_journal) if e["t"] > since][:limit]


# ---------- расписание ----------

ACTIONS = {
    "wake": "Разбудить экран", "sleep": "Погасить экран", "reboot": "Перезагрузить", "poweroff": "Выключить",
    "cast": "Показать экран этого ПК", "uncast": "Вернуть прежний ПК", "msg": "Показать сообщение",
    "msgclear": "Убрать сообщение",
}
DAYS = ["Пн", "Вт", "Ср", "Чт", "Пт", "Сб", "Вс"]  # индекс = time.localtime().tm_wday

_tasks = _load("schedule.json", [])
_done = set()  # (id задачи, "ГГГГ-ММ-ДД ЧЧ:ММ") - уже выполнены в эту минуту


def tasks():
    with _lock:
        return [dict(t) for t in _tasks]


def save_task(t):
    """Добавить или изменить задачу. Возвращает сохранённую."""
    if not re.fullmatch(r"([01]\d|2[0-3]):[0-5]\d", str(t.get("time", ""))):
        raise ValueError("Укажите время в виде 19:00.")
    days = sorted({int(d) for d in t.get("days", []) if str(d).isdigit() and 0 <= int(d) <= 6})
    if not days:
        raise ValueError("Выберите хотя бы один день недели.")
    if t.get("action") not in ACTIONS:
        raise ValueError("Неизвестное действие.")
    target = str(t.get("target", "all"))
    if target != "all" and not target.startswith("group:"):
        raise ValueError("Неизвестно, на каких устройствах выполнять.")
    text = str(t.get("text", "")).strip()[:300]
    if t["action"] == "msg" and not text:
        raise ValueError("Введите текст сообщения.")
    task = {"id": str(t.get("id") or secrets.token_hex(4)), "time": t["time"], "days": days, "action": t["action"],
            "target": target, "text": text, "on": bool(t.get("on", True))}
    with _lock:
        for i, old in enumerate(_tasks):
            if old["id"] == task["id"]:
                _tasks[i] = task
                break
        else:
            _tasks.append(task)
        _tasks.sort(key=lambda x: x["time"])
        _save("schedule.json", _tasks)
    return task


def delete_task(tid):
    with _lock:
        _tasks[:] = [t for t in _tasks if t["id"] != tid]
        _save("schedule.json", _tasks)


def due(now=None):
    """Задачи, которые пора выполнить сейчас; каждая - один раз в свою минуту, даже если проверять чаще."""
    now = now or time.localtime()
    hm, stamp = time.strftime("%H:%M", now), time.strftime("%Y-%m-%d %H:%M", now)
    out = []
    with _lock:
        for t in _tasks:
            if t["on"] and t["time"] == hm and now.tm_wday in t["days"] and (t["id"], stamp) not in _done:
                _done.add((t["id"], stamp))
                out.append(dict(t))
        if len(_done) > 500:
            _done.clear()  # прошедшие минуты больше не совпадут
    return out


def describe(t):
    days = "каждый день" if len(t["days"]) == 7 else "по будням" if t["days"] == [0, 1, 2, 3, 4] else \
        ", ".join(DAYS[d] for d in t["days"])
    where = "все устройства" if t["target"] == "all" else f"группа «{t['target'][6:]}»"
    return f"{t['time']}, {days}: {ACTIONS[t['action']].lower()} — {where}"
