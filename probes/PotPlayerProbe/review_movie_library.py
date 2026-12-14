"""Exercise the WPF movie library against a COPY of a populated v1 sample database."""
import argparse
from contextlib import closing
import json
import os
from pathlib import Path
import site
import sqlite3
import subprocess
import tempfile
import time
import uuid

from probe_tools import TOOLS

site.addsitedir(str(TOOLS / "python"))
from pywinauto import Application
import win32gui
from window_probe import windows

ROOT = Path(__file__).resolve().parents[2]
FACTS = ("Session", "MediaSource", "SessionDay", "Segment", "TimelineEvent", "IngestionCheckpoint", "Metadata")


def db(path):
    return closing(sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True))


def facts(path):
    with db(path) as c:
        return {table: c.execute(f'SELECT * FROM "{table}" ORDER BY rowid').fetchall() for table in FACTS}


def eventually(check):
    end = time.monotonic() + 15
    while time.monotonic() < end:
        if check():
            return
        time.sleep(.15)
    raise AssertionError(f"Timed out waiting for {check}")


def exercise(source, theme):
    folder = Path(tempfile.mkdtemp(prefix="library-ui-", dir=ROOT / "out"))
    history = folder / "pottrace.db"
    with db(source) as old, closing(sqlite3.connect(history)) as target:
        assert old.execute("SELECT max(Version) FROM SchemaVersion").fetchone() == (1,)
        old.backup(target)
    before = facts(history)
    with db(history) as c:
        assert c.execute("SELECT count(*) FROM Movie").fetchone()[0] >= 2
        sessions, played = c.execute("SELECT count(*),sum(PlayedMs) FROM Session WHERE Valid=1").fetchone()
    (folder / "settings.json").write_text(json.dumps({"Theme": theme}), encoding="utf-8")
    exe = ROOT / "src/PotTrace.App/bin/Release/net10.0-windows/PotTrace.exe"
    command = [str(exe), "--data-dir", str(folder), "--channel", "review-" + uuid.uuid4().hex]
    env = dict(os.environ, DOTNET_ROOT=str(TOOLS / "dotnet"))
    def launch():
        return subprocess.Popen([*command, "--show"], env=env)
    def stop(p):
        if p.poll() is None:
            try:
                subprocess.run([*command, "--exit"], timeout=8, env=env, check=True)
                p.wait(timeout=8)
            finally:
                if p.poll() is None:
                    p.terminate()
                    p.wait(timeout=5)
    p = launch()
    def window(title):
        def handle():
            return next((w["hwnd"] for w in windows(p.pid) if w["title"] == title), None)
        eventually(handle)
        w = app.window(handle=handle())
        win32gui.SetWindowPos(w.handle, -1, 0, 0, 0, 0, 0x13)
        return w
    try:
        app = Application(backend="uia").connect(process=p.pid, timeout=15)
        win = window("PotTrace · 播放统计")
        win.wait("visible", timeout=15)
        grid = win.child_window(auto_id="Movies")
        def rows():
            return grid.children(control_type="DataItem")
        eventually(lambda: len(rows()) >= 2)
        first = rows()[0]
        first.click_input()
        first.type_keys("{F2}", set_foreground=False)
        rename = window("重命名影片")
        rename.wait("visible")
        original = rename.child_window(auto_id="Original").window_text()
        rename.child_window(auto_id="NameField").set_edit_text("PotTrace UI sample")
        rename.child_window(auto_id="Save").invoke()
        eventually(lambda: all(w["title"] != "重命名影片" for w in windows(p.pid)))
        search = win.child_window(auto_id="Search")
        refresh = win.child_window(title="筛选 / 刷新", control_type="Button")
        for term in ("PotTrace UI sample", original):
            search.set_edit_text(term)
            refresh.invoke()
            eventually(lambda: len(rows()) == 1)
            eventually(lambda: any(d.window_text() == "PotTrace UI sample" for d in grid.descendants()))
        search.set_edit_text("")
        refresh.invoke()
        eventually(lambda: len(rows()) >= 2)
        first, second = rows()[:2]
        first.select()
        second.iface_selection_item.AddToSelection()
        assert first.is_selected() and second.is_selected()
        second.right_click_input()
        # WPF context menus have a separate popup HWND in the fixture process.
        menu = app.top_window().child_window(title="合并影片…", control_type="MenuItem")
        menu.invoke()
        manager = window("PotTrace · 管理影片来源")
        manager.wait("visible")
        manager.child_window(auto_id="NameInput").set_edit_text("PotTrace merged sample")
        manager.capture_as_image().save(folder / "manage.png")
        manager.child_window(auto_id="Merge").invoke()
        eventually(lambda: all(w["title"] != "PotTrace · 管理影片来源" for w in windows(p.pid)))
        win.child_window(title="详细", control_type="RadioButton").select()
        totals = win.child_window(auto_id="Totals")
        eventually(lambda: totals.exists() and "有效打开" in totals.window_text())
        eventually(lambda: win.child_window(auto_id="MovieTitle").window_text() == "PotTrace merged sample")
        with db(history) as c:
            n, ms, sources = c.execute("""
                SELECT count(*),sum(s.PlayedMs),count(DISTINCT s.SourceId) FROM Session s
                JOIN SourceGroup g ON g.SourceId=s.SourceId JOIN LibraryGroup m ON m.GroupId=g.GroupId
                WHERE s.Valid=1 AND m.DisplayName='PotTrace merged sample'
            """).fetchone()
        assert sources >= 2 and n >= 2
        seconds = ms // 1000
        duration = f"{seconds//3600:02}:{seconds//60%60:02}:{seconds%60:02}"
        eventually(lambda: all(t in totals.window_text() for t in (duration, f"有效打开 {n} 次", f"来源 {sources} 个")))
        win.capture_as_image().save(folder / "summary.png")
        locate = win.child_window(title="定位观看", control_type="Button")
        locate.invoke()
        win.type_keys("{RIGHT}{ENTER}", set_foreground=False)
        eventually(lambda: win.child_window(auto_id="Segments").exists() and
                   win.child_window(auto_id="Segments").children(control_type="DataItem"))
        assert any(row.is_selected() for row in win.child_window(auto_id="Segments").children(control_type="DataItem"))
        win.capture_as_image().save(folder / "session.png")
        stop(p)
        p = launch()
        app = Application(backend="uia").connect(process=p.pid, timeout=15)
        win = window("PotTrace · 播放统计")
        win.wait("visible", timeout=15)
        search = win.child_window(auto_id="Search")
        search.set_edit_text("PotTrace merged sample")
        win.child_window(title="筛选 / 刷新", control_type="Button").invoke()
        grid = win.child_window(auto_id="Movies")
        eventually(lambda: len(rows()) == 1)
        rows()[0].right_click_input()
        app.top_window().child_window(title="管理文件来源…", control_type="MenuItem").invoke()
        manager = window("PotTrace · 管理影片来源")
        manager.wait("visible")
        manager.child_window(auto_id="Detach").click_input()
        confirm = window("解除来源关联")
        confirm.wait("visible")
        confirm.child_window(auto_id="6", control_type="Button").click_input()  # IDYES
        eventually(lambda: all(w["title"] != "PotTrace · 管理影片来源" for w in windows(p.pid)))
    except Exception:
        print("Fixture windows:", [(w["title"], w["cls"]) for w in windows(p.pid)], flush=True)
        raise
    finally:
        stop(p)
    backup, = folder.glob("pottrace.db.before-v2-*")
    assert facts(backup) == before == facts(history) == facts(source)
    with db(history) as c:
        assert c.execute("PRAGMA integrity_check").fetchone() == ("ok",)
        assert c.execute("SELECT max(Version) FROM SchemaVersion").fetchone() == (2,)
        assert c.execute("""SELECT count(*) FROM SourceGroup g JOIN LibraryGroup m ON g.GroupId=m.GroupId
                            WHERE m.DisplayName='PotTrace merged sample'""").fetchone() == (sources - 1,)
    print(f"{theme}: migrated, renamed, searched, merged, drilled down, restarted and detached; "
          f"unchanged {sessions} sessions / {played} ms / {len(before['Segment'])} segments; {folder.name}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sample", type=Path, help="v1 simulator fixture with at least two films and detailed segments")
    parser.add_argument("--theme", choices=("Dark", "Light"), default="Dark")
    args = parser.parse_args()
    exercise(args.sample, args.theme)
