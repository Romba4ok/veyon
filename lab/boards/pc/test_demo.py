"""python test_demo.py - в демонстрации (edition.DEMO) нет ключа админа, поиска досок и запросов управления."""
import os, tempfile

os.environ["APPDATA"] = tempfile.mkdtemp()
import edition

edition.DEMO = True
import admin

assert admin.DEMO and admin.KEY == ""
assert not os.path.exists(admin.KEY_FILE), "в демонстрации ключ админа не создаётся"
for p in ("/api/cmd", "/api/power", "/api/setup", "/api/pair", "/api/group", "/api/meta", "/api/rotate-key", "/api/nettest",
          "/api/schedule", "/api/schedule/delete"):
    assert p not in admin.POSTS, p
for p in ("/api/journal", "/api/schedule", "/api/devstate", "/api/apps"):
    assert p not in admin.GETS, p
for p in ("/api/cast/start", "/api/share/send", "/api/host/pair/open", "/api/stream"):
    assert p in admin.POSTS, p  # показ экрана, файлы и привязки остались
assert admin.settings() == {"demo": True, "version": admin.VERSION}
assert admin.state()["demo"] is True and admin.state()["boards"] == []
print("демонстрация: управления досками нет, показ экрана, файлы и привязки на месте")
