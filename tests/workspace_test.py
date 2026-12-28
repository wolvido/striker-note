"""Exercise the shipped Win32 command paths with disposable vaults."""
from contextlib import contextmanager
import ctypes as c
from ctypes import wintypes as w
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

EXE = Path(sys.argv.pop(1)).resolve()
user = c.WinDLL("user32", use_last_error=True)
kernel = c.WinDLL("kernel32", use_last_error=True)
user.SetProcessDpiAwarenessContext(c.c_void_p(-4))
for api, result, args in [
    (user.FindWindowExW, w.HWND, [w.HWND, w.HWND, w.LPCWSTR, w.LPCWSTR]),
    (user.GetWindowThreadProcessId, w.DWORD, [w.HWND, c.POINTER(w.DWORD)]),
    (user.GetWindowRect, w.BOOL, [w.HWND, c.POINTER(w.RECT)]),
    (user.GetDpiForWindow, w.UINT, [w.HWND]),
    (user.ShowWindow, w.BOOL, [w.HWND, c.c_int]),
    (user.SetWindowPos, w.BOOL, [w.HWND, w.HWND, c.c_int, c.c_int, c.c_int, c.c_int, w.UINT]),
    (user.GetDlgItem, w.HWND, [w.HWND, c.c_int]),
    (user.GetScrollPos, c.c_int, [w.HWND, c.c_int]),
    (user.GetWindowLongW, w.LONG, [w.HWND, c.c_int]),
    (user.SendMessageW, c.c_ssize_t, [w.HWND, w.UINT, w.WPARAM, w.LPARAM]),
    (user.PostMessageW, w.BOOL, [w.HWND, w.UINT, w.WPARAM, w.LPARAM]),
    (kernel.CreateFileW, w.HANDLE, [w.LPCWSTR, w.DWORD, w.DWORD, w.LPVOID, w.DWORD, w.DWORD, w.HANDLE]),
    (kernel.CloseHandle, w.BOOL, [w.HANDLE]),
]:
    api.restype, api.argtypes = result, args

# Keep keyboard input and modal prompts off the interactive desktop.
user.CreateDesktopW.restype = w.HANDLE
user.CreateDesktopW.argtypes = [w.LPCWSTR, w.LPCWSTR, w.LPVOID, w.DWORD, w.DWORD, w.LPVOID]
user.SetThreadDesktop.argtypes = [w.HANDLE]
# Desktops on the same window station share the clipboard. Use a private
# station so a cut/paste test cannot read or replace the user's clipboard.
user.CreateWindowStationW.restype = w.HANDLE
user.SetProcessWindowStation.argtypes = [w.HANDLE]
station = user.CreateWindowStationW(None, 0, 0x02000000, None)
if not station or not user.SetProcessWindowStation(station):
    raise c.WinError(c.get_last_error())
name = c.create_unicode_buffer(256)
if not user.GetUserObjectInformationW(w.HANDLE(station), 2, name, c.sizeof(name), None):
    raise c.WinError(c.get_last_error())
station_name = name.value
if station_name.lower() == "winsta0":
    raise RuntimeError("Cannot isolate the clipboard")
desktop_name = f"StrikerTests{os.getpid()}"
desktop = user.CreateDesktopW(desktop_name, None, None, 0, 0x01FF, None)
if not desktop or not user.SetThreadDesktop(desktop):
    raise c.WinError()


class StartupInfo(c.Structure):
    _fields_ = [("size", w.DWORD), ("reserved", w.LPWSTR), ("desktop", w.LPWSTR),
                ("title", w.LPWSTR), ("geometry", w.DWORD * 8), ("show", w.WORD),
                ("reserved_size", w.WORD), ("data", w.LPVOID), ("streams", w.HANDLE * 3)]


class ProcessInfo(c.Structure):
    _fields_ = [("process", w.HANDLE), ("thread", w.HANDLE), ("pid", w.DWORD), ("tid", w.DWORD)]


kernel.WaitForSingleObject.argtypes = [w.HANDLE, w.DWORD]
kernel.TerminateProcess.argtypes = [w.HANDLE, w.UINT]
kernel.GetExitCodeProcess.argtypes = [w.HANDLE, c.POINTER(w.DWORD)]


send = user.SendMessageW
child = user.FindWindowExW


def wait_for(label, probe, timeout=5):
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        if result := probe():
            return result
        time.sleep(.025)
    raise AssertionError(label)


def text(window):
    buf = c.create_unicode_buffer(1024)
    send(window, 13, len(buf), c.addressof(buf))
    return buf.value


def set_text(window, value):
    buf = c.create_unicode_buffer(value)
    send(window, 12, 0, c.addressof(buf))


def visible(window):
    return user.GetWindowLongW(window, -16) & 0x10000000


class CopyData(c.Structure):
    _fields_ = [("id", c.c_size_t), ("size", w.DWORD), ("data", w.LPVOID)]


class Workspace(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="Striker test ")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.a = self.root / "A.md"
        self.b = self.root / "B.md"
        self.a.write_bytes(b"alpha")
        self.b.write_bytes(b"bravo")

    def launch(self, count=2):
        startup = StartupInfo(c.sizeof(StartupInfo), None, station_name + "\\" + desktop_name)
        self.app = ProcessInfo()
        command = c.create_unicode_buffer(subprocess.list2cmdline([EXE, self.a]))
        os.environ["STRIKER_NOTE_EPHEMERAL"] = "1"
        if not kernel.CreateProcessW(str(EXE), command, None, None, False, 0, None, None,
                                     c.byref(startup), c.byref(self.app)):
            raise c.WinError(c.get_last_error())
        kernel.CloseHandle(self.app.thread)
        self.addCleanup(self.stop)
        self.main = wait_for("isolated app", lambda: self.window("StrikerNote.Main"))
        self.tree = wait_for("tree", lambda: child(self.main, None, "SysTreeView32", None))
        wait_for("root loaded", lambda: self.count() == count)
        self.row = send(self.tree, 0x111C, 0, 0)
        self.surface = user.GetDlgItem(self.main, 127)
        self.title = user.GetDlgItem(self.main, 115)
        self.feedback = user.GetDlgItem(self.main, 116)
        wait_for("active A", lambda: text(self.title) == "A")

    def stop(self):
        if hasattr(self, "main"):
            user.PostMessageW(self.main, 16, 0, 0)
        if kernel.WaitForSingleObject(self.app.process, 3000) != 0:
            kernel.TerminateProcess(self.app.process, 1)
            kernel.WaitForSingleObject(self.app.process, 5000)
        code = w.DWORD()
        kernel.GetExitCodeProcess(self.app.process, c.byref(code))
        kernel.CloseHandle(self.app.process)
        self.assertEqual(code.value, 0)

    def window(self, name):
        hwnd = None
        while hwnd := child(None, hwnd, name, None):
            pid = w.DWORD()
            user.GetWindowThreadProcessId(hwnd, c.byref(pid))
            if pid.value == self.app.pid:
                return hwnd

    def editor(self):
        view = None
        while view := child(self.main, view, "StrikerNote.Editor", None):
            if visible(view):
                return view
        self.fail("Missing active editor")

    def count(self):
        return send(self.tree, 0x1105, 0, 0)

    def click(self, index):
        pos = ((index * self.row + self.row // 2) << 16) | 60
        send(self.surface, 0x201, 1, pos)
        send(self.surface, 0x202, 0, pos)

    def command(self, action):
        send(self.main, 0x111, action, 0)

    def drag_item(self, source, target):
        def point(i):
            return ((i*self.row+self.row//2)<<16)|60
        send(self.surface,0x201,1,point(source))
        send(self.surface,0x200,1,point(target))
        send(self.surface,0x202,0,point(target))

    def test_drag_open_note(self):
        dest=self.root/"Archive"
        dest.mkdir()
        self.a.write_bytes(b"[[./B]]")
        self.b.write_bytes(b"[[/A.md]]")
        self.launch(3)
        self.drag_item(1,0)
        moved=dest/"A.md"
        wait_for("note moved",moved.exists)
        self.assertFalse(self.a.exists())
        wait_for("incoming link",lambda:b"Archive/A" in self.b.read_bytes())
        wait_for("outgoing link",lambda:"/B.md" in text(self.editor()))
        send(self.editor(),177,0,0)
        send(self.editor(),258,ord("!"),1)
        wait_for("save at destination",lambda:not send(self.editor(),0xB8,0,0))
        self.assertTrue(moved.read_bytes().startswith(b"!"))
        self.assertFalse(self.a.exists())

    def test_drag_hover(self):
        dest=self.root/"Archive"/"Child"
        dest.mkdir(parents=True)
        self.launch(3)
        top=((self.row//2)<<16)|60
        second=top+(self.row<<16)
        send(self.surface,0x201,1,second)
        send(self.surface,0x200,1,top)
        wait_for("folder opened on hover",lambda:self.count()==4)
        time.sleep(.25)
        send(self.surface,0x200,1,second)
        send(self.surface,0x202,0,second)
        wait_for("move to revealed folder",lambda:(dest/"A.md").exists())

    def test_drag_nested_folder(self):
        src=self.root/"Archive"
        (src/"Child").mkdir(parents=True)
        (src/"Child"/"Inside.md").write_bytes(b"[[../../B]]")
        dest=self.root/"Target"
        dest.mkdir()
        self.a.write_bytes(b"[[Archive/Child/Inside]]")
        self.launch(4)
        self.drag_item(0,1)
        moved=dest/"Archive"/"Child"/"Inside.md"
        wait_for("folder moved",moved.exists)
        wait_for("incoming folder link",lambda:"Target/Archive/Child/Inside" in text(self.editor()))
        wait_for("outgoing folder link",lambda:b"/B.md" in moved.read_bytes())

    def test_sidebar_reverse(self):
        self.launch()
        def edge():
            r = w.RECT()
            user.GetWindowRect(self.surface, c.byref(r))
            return r.right if visible(self.surface) else None

        start = edge()
        self.command(110)
        wait_for("sidebar moving", lambda: edge() != start)
        self.command(110)
        wait_for("sidebar returned to original width", lambda: edge() == start)
        self.assertEqual(text(self.editor()), "alpha")

    def test_sidebar_toggle(self):
        self.launch()
        toggle=user.GetDlgItem(self.main,110)
        before=w.RECT()
        after=w.RECT()
        user.GetWindowRect(toggle,c.byref(before))
        self.assertEqual(text(toggle),"Hide file sidebar")
        send(toggle,0xf5,0,0)
        wait_for("sidebar closed",lambda:not visible(self.surface))
        user.GetWindowRect(toggle,c.byref(after))
        self.assertEqual((before.left,before.top),(after.left,after.top))
        self.assertEqual(text(toggle),"Show file sidebar")
        send(toggle,0xf5,0,0)
        wait_for("sidebar reopened",lambda:visible(self.surface))
        self.assertEqual(text(toggle),"Hide file sidebar")

    def move_dialog(self,row):
        user.PostMessageW(self.surface,0x205,0,((self.row*row+self.row//2)<<16)|60)
        wait_for("file menu",lambda:self.window("#32768"))
        for key in (40,40,40,40,13):
            user.PostMessageW(self.main,256,key,1)
        dialog=wait_for("vault folder picker",lambda:self.window("#32770"))
        self.assertTrue(text(dialog).startswith("Move"))
        return dialog

    def test_move_note_dialog(self):
        dest=self.root/"Projects"/"Writing"
        dest.mkdir(parents=True)
        self.launch(3)
        dialog=self.move_dialog(1)
        field=user.GetDlgItem(dialog,301)
        results=user.GetDlgItem(dialog,303)
        set_text(field,"nowhere")
        self.assertEqual(send(results,0x18B,0,0),0)
        self.assertTrue(text(user.GetDlgItem(dialog,302)))
        set_text(field,"writing")
        self.assertEqual(send(results,0x18B,0,0),1)
        send(dialog,0x111,1,0)
        wait_for("move note to nested folder",lambda:(dest/"A.md").exists())
        self.assertFalse(self.a.exists())

    def test_move_folder_dialog(self):
        (self.root/"Archive"/"Inside").mkdir(parents=True)
        dest=self.root/"Projects"
        dest.mkdir()
        self.launch(4)
        dialog=self.move_dialog(0)
        self.assertEqual(send(user.GetDlgItem(dialog,303),0x18B,0,0),1)
        send(dialog,0x111,2,0)
        self.assertTrue((self.root/"Archive"/"Inside").exists())
        dialog=self.move_dialog(0)
        send(dialog,0x111,1,0)
        wait_for("move folder",lambda:(dest/"Archive"/"Inside").exists())

    def test_folder_menu(self):
        folder=self.root/"Parent"
        folder.mkdir()
        self.launch(3)
        user.PostMessageW(self.surface,0x205,0,((self.row//2)<<16)|60)
        try:
            wait_for("folder context menu",lambda:self.window("#32768"))
            for key in (0x28,0x28,13):
                user.PostMessageW(self.main,256,key,1)
            prompt=wait_for("folder prompt",lambda:self.window("#32770"))
            set_text(user.GetDlgItem(prompt,301),"Child")
            send(prompt,0x111,1,0)
            wait_for("subfolder created",lambda:(folder/"Child").is_dir())
        finally:
            user.PostMessageW(self.main,0x1F,0,0)

    def test_sidebar_menu(self):
        self.launch()
        pos=((self.row+self.row//2)<<16)|60
        user.PostMessageW(self.surface,0x205,0,pos)
        try:
            wait_for("note context menu",lambda:self.window("#32768"))
            self.assertEqual(text(self.title),"A")
            for key in (0x28,13):
                user.PostMessageW(self.main,256,key,1)
            wait_for("open from context menu",lambda:text(self.title)=="B")
        finally:
            user.PostMessageW(self.main,0x1F,0,0)

    def test_sidebar_rename(self):
        self.launch()
        self.click(1)
        user.PostMessageW(self.tree,256,0x71,1)
        prompt=wait_for("rename prompt",lambda:self.window("#32770"))
        field=user.GetDlgItem(prompt,301)
        self.assertEqual(text(field),"B")
        set_text(field,"bad:name")
        send(prompt,0x111,1,0)
        self.assertTrue(text(user.GetDlgItem(prompt,302)))
        set_text(field,"Changed")
        send(prompt,0x111,1,0)
        wait_for("renamed",lambda:(self.root/"Changed.md").exists())
        self.assertEqual(text(self.title),"Changed")

    def test_drag_root_and_descendant(self):
        parent=self.root/"Parent"
        parent.mkdir()
        (parent/"Child").mkdir()
        (parent/"C.md").write_bytes(b"nested")
        self.launch(3)
        self.click(0)
        wait_for("expanded folder",lambda:self.count()==5)
        time.sleep(.25)
        self.drag_item(0,1)
        self.assertTrue((parent/"Child").exists())
        self.drag_item(2,6)
        wait_for("moved to root",lambda:(self.root/"C.md").exists())
        self.assertEqual((self.root/"C.md").read_bytes(),b"nested")

    def test_drag_collision(self):
        dest=self.root/"Archive"
        dest.mkdir()
        existing=dest/"A.md"
        existing.write_bytes(b"other")
        self.launch(3)
        for action in (2,1):
            send(self.surface,0x201,1,((self.row+self.row//2)<<16)|60)
            pos=((self.row//2)<<16)|60
            send(self.surface,0x200,1,pos)
            user.PostMessageW(self.surface,0x202,0,pos)
            dialog=wait_for("collision dialog",lambda:self.window("#32770"))
            self.assertEqual(text(user.GetDlgItem(dialog,1)),"Keep both")
            send(dialog,0x111,action,0)
            if action==2: self.assertEqual(self.a.read_bytes(),b"alpha")
        moved=dest/"A (2).md"
        wait_for("kept both",moved.exists)
        self.assertEqual(existing.read_bytes(),b"other")
        self.assertEqual(moved.read_bytes(),b"alpha")
        send(user.GetDlgItem(self.main,146),0xf5,0,0)
        wait_for("undo with original name",self.a.exists)
        self.assertFalse(moved.exists())

    def test_undo_folder(self):
        src=self.root/"Archive"
        src.mkdir()
        (src/"Inside.md").write_bytes(b"hello")
        self.a.write_bytes(b"[[Archive/Inside]]")
        dest=self.root/"Target"
        dest.mkdir()
        self.launch(4)
        self.drag_item(0,1)
        wait_for("updated incoming",lambda:"Target/Archive/Inside" in text(self.editor()))
        self.command(146)
        wait_for("restored folder",lambda:(src/"Inside.md").exists())
        wait_for("restored link",lambda:"Target/" not in text(self.editor()))

    def test_undo_blocked(self):
        dest=self.root/"Archive"
        dest.mkdir()
        self.launch(3)
        self.drag_item(1,0)
        wait_for("moved",(dest/"A.md").exists)
        self.a.write_bytes(b"new")
        self.command(146)
        self.assertEqual(self.a.read_bytes(),b"new")
        self.assertEqual((dest/"A.md").read_bytes(),b"alpha")

    def test_drag_edge_scroll(self):
        for i in range(120):
            (self.root/f"Note{i:03}.md").write_bytes(b"test")
        self.launch(122)
        area=w.RECT()
        user.GetWindowRect(self.surface,c.byref(area))
        send(self.surface,0x201,1,((self.row//2)<<16)|60)
        send(self.surface,0x200,1,((area.bottom-area.top-3)<<16)|60)
        preview=wait_for("drag preview",lambda:self.window("StrikerNote.DragPreview"))
        before=w.RECT()
        user.GetWindowRect(preview,c.byref(before))
        time.sleep(.7)
        outside=(self.row<<16)|(area.right-area.left+40)
        send(self.surface,0x200,1,outside)
        after=w.RECT()
        user.GetWindowRect(preview,c.byref(after))
        self.assertGreater(after.left,before.left)
        self.assertLess(after.top,before.top)
        send(self.surface,0x202,0,outside)
        self.assertTrue(self.a.exists())
        self.assertFalse(self.window("StrikerNote.DragPreview"))
        self.click(0)
        wait_for("scrolled down",lambda:text(self.title).startswith("Note"))

    def test_drag_cancel(self):
        (self.root/"Archive"/"Child").mkdir(parents=True)
        self.launch(3)
        first=send(self.tree,0x110A,0,0)
        for _ in range(2):
            send(self.surface,0x201,1,((self.row+self.row//2)<<16)|60)
            send(self.surface,0x200,1,((self.row//2)<<16)|60)
            preview=wait_for("drag preview",lambda:self.window("StrikerNote.DragPreview"))
            self.assertTrue(visible(preview))
            self.assertEqual(text(preview),"A")
            wait_for("expanded",lambda:send(self.tree,0x1127,first,32)&32)
            send(self.tree,256,27,1)
            self.assertFalse(self.window("StrikerNote.DragPreview"))
            wait_for("collapsed",lambda:not (send(self.tree,0x1127,first,32)&32))
            time.sleep(.25)
        self.assertTrue(self.a.exists())

    def two_tabs(self):
        self.launch()
        self.click(1)
        self.assertEqual(text(self.title), "B")
        self.click(0)
        self.assertEqual(text(self.title), "A")

    def test_bounded_back_history(self):
        self.launch()
        self.click(1)
        for _ in range(259):
            self.command(108)
        self.assertEqual(text(self.title), "A")
        for i in range(256):
            self.command(104)
            self.assertEqual(text(self.title), "A" if i % 2 else "B")
        self.command(104)
        self.assertEqual(text(self.title), "A")

    def test_shared_editor_preserves_tab_state(self):
        self.a.write_bytes(b"paragraph of text\n" * 600)
        self.launch()
        ed = self.editor()
        send(ed, 177, 0, 0)
        send(ed, 258, ord("!"), 1)
        send(ed, 0x115, 3, 0)  # WM_VSCROLL, SB_PAGEDOWN
        position = user.GetScrollPos(ed, 1)
        self.assertGreater(position, 0)
        self.click(1)
        self.assertEqual(self.editor(), ed)
        self.assertIsNone(child(self.main, ed, "StrikerNote.Editor", None))
        self.assertEqual(user.GetScrollPos(ed, 1), 0)
        self.assertEqual(text(ed), "bravo")
        self.command(109)
        self.assertEqual(self.editor(), ed)
        self.assertEqual(user.GetScrollPos(ed, 1), position)
        send(ed, 0x304, 0, 0)
        self.assertTrue(text(ed).startswith("paragraph"))
        self.command(108)
        self.assertEqual(text(ed), "bravo")

    def test_pending_save_survives_navigation(self):
        self.two_tabs()
        for delay in (.1, .8):
            with self.subTest(switch_after=delay):
                original = self.editor()
                expected = b"!" + self.a.read_bytes()
                handle = kernel.CreateFileW(str(self.a), 0x80000000, 1, None, 3, 128, None)
                self.assertNotEqual(handle, c.c_void_p(-1).value)
                try:
                    send(self.editor(), 177, 0, 0)
                    send(self.editor(), 258, ord("!"), 1)
                    self.assertTrue(send(original, 0xB8, 0, 0))  # EM_GETMODIFY
                    time.sleep(delay)
                    self.command(108)
                    self.assertEqual(text(self.title), "B")
                finally:
                    kernel.CloseHandle(handle)
                try:
                    def saved():
                        # ReplaceFileW can briefly deny a read during the swap.
                        try:
                            return self.a.read_bytes() == expected
                        except (PermissionError, FileNotFoundError):
                            return False
                    wait_for("pending retry was lost", saved, 3)
                    self.assertEqual(self.a.read_bytes(), expected)
                finally:
                    self.command(109)
                    self.assertEqual(text(self.editor()).encode(), expected)
                    self.command(102)

    def test_outline_navigation(self):
        self.a.write_text("# First\n~~~\n# ignored\n~~~\n## Second\nBody")
        self.launch()
        self.command(154)
        pane = user.GetDlgItem(self.main, 155)
        self.assertTrue(visible(pane))
        self.assertEqual(text(pane), "Outline (2)")
        row = (30*user.GetDpiForWindow(pane)+48)//96
        point = ((row + row//2) << 16) | 20
        send(pane, 0x201, 1, point)
        send(pane, 0x202, 0, point)
        send(self.editor(), 258, ord("!"), 1)
        self.assertIn("!## Second", text(self.editor()))
        wait_for("outline edit", lambda: text(pane) == "Outline (1)")
        self.click(1)
        self.assertEqual(text(pane), "Outline (0)")
        self.command(154)
        self.assertFalse(visible(pane))

    def test_outline_scroll_and_jump(self):
        self.a.write_text("".join(f"## Section {i:03}\nBody\n" for i in range(100)))
        self.launch()
        self.command(154)
        pane = user.GetDlgItem(self.main, 155)
        bounds = w.RECT()
        user.GetClientRect(pane, c.byref(bounds))
        row = (30*user.GetDpiForWindow(pane)+48)//96
        # Drag the custom thumb to the end, then hit the final visible row.
        x = bounds.right - 4
        send(pane, 0x201, 1, (5 << 16) | x)
        send(pane, 0x200, 1, (bounds.bottom << 16) | x)
        send(pane, 0x202, 0, (bounds.bottom << 16) | x)
        point = ((bounds.bottom-row//2) << 16) | 30
        send(pane, 0x201, 1, point)
        send(pane, 0x202, 0, point)
        send(self.editor(), 258, ord("!"), 1)
        buf = c.create_unicode_buffer(4096)
        send(self.editor(), 13, len(buf), c.addressof(buf))
        self.assertIn("!## Section 099", buf.value)

    def test_pin_main_tab(self):
        self.launch()
        strip = child(self.main, None, "StrikerNote.Tabs", None)
        user.PostMessageW(strip, 0x7b, strip, -1)
        wait_for("tab menu", lambda: self.window("#32768"))
        for key in (40, 40, 40, 13):
            user.PostMessageW(strip, 256, key, 1)
        wait_for("pin menu dismissed", lambda: not self.window("#32768"))
        self.click(1)
        self.assertEqual(text(self.title), "B")
        dpi = user.GetDpiForWindow(strip)
        bar = w.RECT()
        user.GetClientRect(strip, c.byref(bar))
        width = min(round(208*dpi/96), (bar.right-round(42*dpi/96))//2)
        button = (round(28*dpi/96)<<16) | (width-round(14*dpi/96))
        pin = button - round(23*dpi/96)
        send(strip, 0x202, 0, pin)  # Unpin without switching tabs.
        self.assertEqual(text(self.title), "B")
        send(strip, 0x202, 0, pin)  # Pin again.
        self.assertEqual(text(self.title), "B")
        send(strip, 0x202, 0, (round(28*dpi/96)<<16) | 24)
        self.assertEqual(text(self.title), "A")
        send(strip, 0x202, 0, button)  # The separate close button still works.
        self.assertEqual(text(self.title), "B")

    def test_tab_menu(self):
        self.two_tabs()
        strip=child(self.main,None,"StrikerNote.Tabs",None)
        def choose(*keys):
            user.PostMessageW(strip,0x7b,strip,-1)
            wait_for("tab menu",lambda:self.window("#32768"))
            for key in (*keys,13):
                user.PostMessageW(strip,256,key,1)
        choose(40,40)
        wait_for("close selected tab",lambda:text(self.title)=="B")
        choose(40)
        wait_for("new blank tab",lambda:not visible(self.title))

    def test_menu_format_and_copy_link(self):
        self.launch()
        editor=self.editor()
        self.command(106)
        send(editor,177,0,5)
        user.PostMessageW(editor,0x7b,editor,-1)
        wait_for("editor menu",lambda:self.window("#32768"))
        for key in (40,40,40,39,13):  # Format > Bold
            user.PostMessageW(editor,256,key,1)
        wait_for("format selection",lambda:text(editor)=="**alpha**")
        user.PostMessageW(self.surface,0x205,0,((self.row+self.row//2)<<16)|60)
        wait_for("file menu",lambda:self.window("#32768"))
        for key in (40,40,40,40,40,39,13):  # Copy path > Copy internal link
            user.PostMessageW(self.main,256,key,1)
        wait_for("menu closed",lambda:not self.window("#32768"))
        send(editor,177,0,-1)
        send(editor,0x302,0,0)
        self.assertEqual(text(editor),"[[B]]")

    def test_table_commands(self):
        self.launch()
        editor = self.editor()
        send(editor, 177, 5, 5)

        def menu_item(*keys):
            user.PostMessageW(editor, 0x7b, editor, -1)  # keyboard context menu
            wait_for("table context menu", lambda: self.window("#32768"))
            for key in (*keys, 13):
                user.PostMessageW(editor, 256, key, 1)

        menu_item(40,40,40,40,39)  # Insert > Table
        wait_for("insert table", lambda: "Column 1" in text(editor))
        send(editor, 258, ord("A"), 1)
        send(editor, 258, 9, 1)
        send(editor, 258, ord("B"), 1)
        send(editor, 258, 13, 1)
        send(editor, 258, ord("x"), 1)
        expected = "alpha\r\r| A | B |\r| --- | --- |\r|  | x |\r"
        self.assertEqual(text(editor), expected)
        menu_item(40,39,40)  # Row > Insert row below
        wait_for("add row below", lambda: text(editor) == expected + "|  |  |\r")
        send(editor, 0x304, 0, 0)
        self.assertEqual(text(editor), expected)
        self.command(102)
        wait_for("table autosave", lambda: not send(editor, 0xB8, 0, 0))
        self.assertEqual(self.a.read_text(), expected.replace("\r","\n"))

    def test_properties_and_tags(self):
        self.b.write_bytes(b"---\nstatus: In progress\ntags: [project/alpha, blue]\n---\n#blue and #test")
        self.launch()
        self.command(152)
        editor = self.editor()
        self.assertEqual(text(editor), "---\rproperty: \r---\ralpha")
        for ch in "priority":
            send(editor,258,ord(ch),1)
        self.assertEqual(text(editor), "---\rpriority: \r---\ralpha")
        send(editor,258,9,1)
        for ch in "High":
            send(editor,258,ord(ch),1)
        self.assertEqual(text(editor), "---\rpriority: High\r---\ralpha")
        self.command(151)
        panel = child(self.main, None, "StrikerNote.Search", None)
        field = child(panel, None, "Edit", None)
        results = child(panel, None, "StrikerNote.PanelList", None)
        wait_for("tags including parent", lambda: visible(results) and text(results) == "Results (4)")
        set_text(field,"[status:in progress]")
        wait_for("property match", lambda: text(results) == "Results (1)")
        user.PostMessageW(field,256,13,0)
        wait_for("property navigation",lambda: text(self.title)=="B")

    def test_typing_after_metadata(self):
        self.a.write_bytes(b"---\nflag: true\n---\nbody")
        self.launch()
        editor = self.editor()
        send(editor,258,8,1)
        send(editor,258,ord("!"),1)
        self.assertEqual(text(editor),"---\rflag: true\r---\r!body")

    def test_tag_rename(self):
        self.a.write_bytes(b"---\ntags: [work, other]\n---\n#work/dev")
        self.b.write_bytes(b"#work #workshop " + bytes([96]) + b"#work" + bytes([96]))
        self.launch()
        self.command(151)
        panel = child(self.main, None, "StrikerNote.Search", None)
        field = child(panel, None, "Edit", None)
        results = child(panel, None, "StrikerNote.PanelList", None)
        wait_for("tags loaded", lambda: text(results) == "Results (4)")
        user.PostMessageW(field,256,40,1)
        user.PostMessageW(field,256,113,1)
        wait_for("rename prompt",lambda: text(field)=="#work -> #")
        set_text(field,"#work -> #project")
        wait_for("rename action",lambda: text(results) == "Results (1)")
        user.PostMessageW(field,256,13,1)
        dialog=wait_for("tag confirmation",lambda:self.window("#32770"))
        send(dialog,0x111,6,0)
        wait_for("tag updated",lambda: "#project/dev" in text(self.editor()))
        self.assertEqual(self.b.read_bytes(),b"#project #workshop "+bytes([96])+b"#work"+bytes([96]))
        wait_for("open tags saved",lambda: not send(self.editor(),0xB8,0,0))
        self.assertEqual(self.a.read_bytes(),b"---\ntags: [project, other]\n---\n#project/dev")

    def test_tag_completion(self):
        self.b.write_bytes(b"example #project/alpha")
        self.two_tabs()
        editor = self.editor()
        menu = user.GetDlgItem(self.main, 150)
        send(editor,177,5,5)
        for ch in " #pro":
            send(editor,258,ord(ch),1)
        wait_for("tag menu",lambda: visible(menu))
        user.PostMessageW(editor,256,9,1)
        wait_for("tag completed",lambda: text(editor)=="alpha #project/alpha")

    def test_embed_navigation(self):
        self.a.write_bytes(b"![[B#Part]]\nTail")
        self.b.write_bytes(b"# Part\nHello from B")
        self.launch()
        editor=self.editor()
        dpi=user.GetDpiForWindow(editor)
        point=((17*dpi//96)<<16) | (68*dpi//96)
        send(editor,0x201,1,point)
        send(editor,0x202,0,point)
        wait_for("open embedded note",lambda:text(self.title)=="B")
        self.command(104)
        wait_for("return to host",lambda:text(self.title)=="A")
        self.assertEqual(text(self.editor()),"![[B#Part]]\rTail")
        self.assertEqual(self.a.read_bytes(),b"![[B#Part]]\nTail")

    def test_anchor_completion(self):
        self.b.write_bytes(b"# Planning\nFirst step ^todo")
        self.two_tabs()
        editor=self.editor()
        menu=user.GetDlgItem(self.main,150)
        for fragment, expected in [("[[B#Pl", "[[B#Planning]]"), ("[[B#^to", "[[B#^todo]]")]:
            send(editor,177,0,-1)
            for ch in fragment:
                send(editor,258,ord(ch),1)
            wait_for("anchor choices",lambda:visible(menu))
            user.PostMessageW(editor,256,9,1)
            wait_for("anchor insertion",lambda:text(editor)==expected)

    def test_direct_link(self):
        self.a.write_bytes(b"intro\n[[B|Destination]]")
        self.launch()
        editor=self.editor()
        dpi=user.GetDpiForWindow(editor)
        point=((43*dpi//96)<<16) | (64*dpi//96)
        send(editor,0x201,1,point)
        send(editor,0x202,0,point)
        wait_for("follow link click",lambda:text(self.title)=="B")
        self.command(104)
        self.assertEqual(text(self.title),"A")
        self.command(153)
        self.assertEqual(text(self.title),"B")

    def test_link_suggestions(self):
        self.two_tabs()
        editor = self.editor()
        menu = user.GetDlgItem(self.main, 150)
        send(editor, 177, 0, 0)
        for ch in "[[b":
            send(editor, 258, ord(ch), 1)
        wait_for("filtered link suggestions", lambda: visible(menu))
        user.PostMessageW(editor, 256, 9, 1)
        wait_for("complete link", lambda: text(editor) == "[[B]]alpha")
        self.assertFalse(visible(menu))
        send(editor, 0x304, 0, 0)
        self.assertEqual(text(editor), "[[balpha")

    def test_update_links_on_title_edit(self):
        closed = self.root / "C.md"
        closed.write_bytes(b"\xef\xbb\xbf[[A#Heading|read]]\r\n[go](A.md)\n~~~\n[[A]]\n~~~")
        self.launch(3)
        self.click(1)
        set_text(self.editor(), "draft [[A]]")
        self.click(0)
        set_text(self.title, "New title")
        send(self.title, 256, 13, 0)
        wait_for("link update", lambda: "Updated links" in text(self.feedback))
        self.assertEqual(closed.read_bytes(),
                         b"\xef\xbb\xbf[[New title#Heading|read]]\r\n[go](New%20title.md)\n~~~\n[[A]]\n~~~")
        self.click(0)
        wait_for("open draft selected", lambda: text(self.title) == "B")
        self.assertEqual(text(self.editor()), "draft [[New title]]")
        wait_for("saved draft", lambda: not send(self.editor(), 0xB8, 0, 0))
        self.assertEqual(self.b.read_bytes(), b"draft [[New title]]")

    def test_rename_skips_locked_note(self):
        self.b.write_bytes(b"[[A]]")
        self.launch()
        handle = kernel.CreateFileW(str(self.b), 0x80000000, 1, None, 3, 128, None)
        self.assertNotEqual(handle, c.c_void_p(-1).value)
        try:
            set_text(self.title, "Awesome")
            send(self.title, 256, 13, 0)
            wait_for("locked note warning", lambda: "Could not check or update" in text(self.feedback))
            self.assertEqual(self.b.read_bytes(), b"[[A]]")
            self.assertTrue((self.root / "Awesome.md").exists())
        finally:
            kernel.CloseHandle(handle)

    def test_open_linked_file_during_rename(self):
        self.b.write_bytes(b"[[A]]")
        self.launch()
        set_text(self.title, "Awesome")
        send(self.title, 256, 13, 0)
        self.click(1)
        wait_for("opened linked note", lambda: text(self.title) == "B")
        wait_for("linked note updated", lambda: text(self.editor()) == "[[Awesome]]")
        wait_for("linked note saved", lambda: not send(self.editor(), 0xB8, 0, 0))
        self.assertEqual(self.b.read_bytes(), b"[[Awesome]]")

    def test_save_during_edit_rename_and_close(self):
        original = b"large text for background saving\n" * 30000
        self.a.write_bytes(original)
        self.launch()
        editor = self.editor()
        send(editor, 177, 0, 0)
        send(editor, 258, ord("a"), 1)
        self.command(102)
        send(editor, 258, ord("b"), 1)
        self.command(102)
        wait_for("newest revision", lambda: not send(editor, 0xB8, 0, 0))
        self.assertEqual(self.a.read_bytes(), b"ab" + original)
        send(editor, 258, ord("c"), 1)
        self.command(102)
        send(editor, 258, ord("d"), 1)
        set_text(self.title, "Renamed")
        send(self.title, 256, 13, 0)
        renamed = self.root / "Renamed.md"
        self.assertEqual(renamed.read_bytes(), b"abcd" + original)
        send(editor, 258, ord("e"), 1)
        self.command(102)
        send(editor, 258, ord("f"), 1)
        self.command(107)
        self.assertFalse(self.a.exists())
        self.assertEqual(renamed.read_bytes(), b"abcdef" + original)

    def test_rename_respects_other_open_document(self):
        self.two_tabs()
        self.b.rename(self.root / "Moved.md")
        set_text(self.title, "B")
        send(self.title, 256, 13, 0)
        self.assertTrue(self.a.exists() and not self.b.exists())
        self.assertTrue(text(self.feedback))
        send(self.title, 256, 27, 0)
        set_text(self.title, "Renamed")
        send(self.title, 256, 13, 0)
        self.assertEqual((self.root / "Renamed.md").read_bytes(), b"alpha")
        self.command(108)
        self.assertEqual(text(self.editor()), "bravo")
        self.command(104)
        self.assertEqual(text(self.title), "Renamed")

    def shell_open(self, path):
        data = c.create_unicode_buffer(str(path))
        request = CopyData(1, c.sizeof(data), c.addressof(data))
        self.assertTrue(send(self.main, 0x4A, 0, c.addressof(request)))

    def test_external_change_and_cancelled_close(self):
        self.two_tabs()
        send(self.editor(), 177, 0, 0)
        send(self.editor(), 258, ord("!"), 1)
        self.a.write_bytes(b"external")
        self.command(102)
        wait_for("external conflict", lambda: "changed on disk" in text(self.feedback))
        self.assertEqual(self.a.read_bytes(), b"external")
        with tempfile.TemporaryDirectory() as other:
            self.shell_open(other)
            dialog = wait_for("vault discard prompt", lambda: self.window("#32770"))
            send(dialog, 0x111, 7, 0)
            wait_for("vault switch cancelled", lambda: not self.window("#32770"))
            self.assertEqual(text(self.editor()), "!alpha")
            self.assertEqual(self.count(), 2)
        for message, action in [(0x111, 107), (16, 0)]:
            user.PostMessageW(self.main, message, action, 0)
            dialog = wait_for("discard prompt", lambda: self.window("#32770"))
            send(dialog, 0x111, 7, 0)  # IDNO
            wait_for("close cancelled", lambda: not self.window("#32770"))
            self.assertEqual(text(self.editor()), "!alpha")
            self.assertEqual(self.a.read_bytes(), b"external")
        self.a.write_bytes(b"alpha")
        self.command(102)
        wait_for("manual save completed", lambda: not send(self.editor(), 0xB8, 0, 0))
        self.assertEqual(self.a.read_bytes(), b"!alpha")

    def test_permanent_lock_and_manual_retry(self):
        self.launch()
        handle = kernel.CreateFileW(str(self.a), 0x80000000, 1, None, 3, 128, None)
        self.assertNotEqual(handle, c.c_void_p(-1).value)
        try:
            send(self.editor(), 177, 0, 0)
            send(self.editor(), 258, ord("!"), 1)
            wait_for("lock failure not reported", lambda: "Autosave failed" in text(self.feedback))
            self.assertEqual(self.a.read_bytes(), b"alpha")
            self.assertEqual(text(self.editor()), "!alpha")
        finally:
            kernel.CloseHandle(handle)
        self.command(102)
        wait_for("manual save completed", lambda: not send(self.editor(), 0xB8, 0, 0))
        self.assertEqual(self.a.read_bytes(), b"!alpha")
        self.assertFalse(text(self.feedback))

    def test_duplicate_launch_case_rename_and_outside_tab(self):
        self.launch()
        original = self.editor()
        set_text(self.title, "a")
        send(self.title, 256, 13, 0)
        self.assertIn("a.md", [p.name for p in self.root.iterdir()])
        with tempfile.TemporaryDirectory() as other:
            outside = Path(other) / "outside.md"
            outside.write_bytes(b"outside")
            self.shell_open(outside)
            wait_for("outside tab", lambda: text(self.title) == "outside")
            self.shell_open(self.a)
            self.shell_open(self.a)
            wait_for("same tab", lambda: self.editor() == original)
            self.command(108)
            self.assertEqual(text(self.title), "outside")
            self.command(108)
            self.assertEqual(self.editor(), original)
            self.command(108)
            self.command(107)

    def test_link_settings_back_and_undo(self):
        self.a.write_bytes(b"[[B]]")
        self.launch()
        send(self.editor(), 177, 2, 2)
        self.command(105)
        wait_for("link", lambda: text(self.title) == "B")
        self.command(122)
        self.assertFalse(visible(self.title))
        self.command(104)
        self.assertEqual(text(self.title), "A")
        self.command(153)
        self.assertEqual(text(self.title), "B")
        self.command(104)
        self.assertEqual(text(self.title), "A")
        send(self.editor(), 258, ord("!"), 1)
        self.assertEqual(text(self.editor()), "[[!B]]")
        send(self.editor(), 0x304, 0, 0)
        self.assertEqual(text(self.editor()), "[[B]]")

    @contextmanager
    def keyboard(self, editor):
        thread = user.GetWindowThreadProcessId(editor, None)
        test_thread = kernel.GetCurrentThreadId()
        self.assertTrue(user.AttachThreadInput(test_thread, thread, True))
        keys = (c.c_ubyte * 256)()
        try:
            yield keys
        finally:
            user.SetKeyboardState((c.c_ubyte * 256)())
            user.AttachThreadInput(test_thread, thread, False)

    def test_formatting_and_command_palette(self):
        self.launch()
        ed = self.editor()
        def ctrl(letter):
            with self.keyboard(ed) as keys:
                keys[0x11] = 0x80
                self.assertTrue(user.SetKeyboardState(keys))
                user.PostMessageW(ed, 256, ord(letter), 1)
                time.sleep(.08)

        for mode in ("live", "source"):
            for key, mark in (("B", "**"), ("I", "*")):
                send(ed, 177, 0, -1)
                ctrl(key)
                self.assertEqual(text(ed), mark + "alpha" + mark)
                ctrl(key)
                self.assertEqual(text(ed), "alpha")
                send(ed, 0x304, 0, 0)
                self.assertEqual(text(ed), mark + "alpha" + mark)
                send(ed, 0x304, 0, 0)
                self.assertEqual(text(ed), "alpha")
            self.command(103)
        send(ed, 177, 0, -1)
        ctrl("P")
        panel = child(self.main, None, "StrikerNote.Search", None)
        self.assertTrue(visible(panel))
        field = child(panel, None, "Edit", None)
        set_text(field, "highlight")
        user.PostMessageW(field, 256, 13, 0)
        wait_for("highlight command", lambda: text(ed) == "==alpha==")
        ctrl("O")
        self.assertTrue(visible(panel))
        set_text(field, "bravo")
        results = child(panel, None, "StrikerNote.PanelList", None)
        wait_for("quick switch", lambda: visible(results) and text(results) == "Results (1)")
        user.PostMessageW(field, 256, 13, 0)
        wait_for("switched", lambda: text(self.title) == "B")

    def test_tasks_and_numbering(self):
        self.a.write_bytes(b"intro\n- [ ] sample\n\n9. ninth")
        self.launch()
        ed = self.editor()
        dpi = user.GetDpiForWindow(ed)
        point = round(40*dpi/96) | round(43*dpi/96) << 16
        send(ed, 0x201, 1, point)
        send(ed, 0x202, 0, point)
        self.assertIn("- [x] sample", text(ed))
        send(ed, 0x304, 0, 0)
        self.assertIn("- [ ] sample", text(ed))
        send(ed, 177, len(text(ed)), len(text(ed)))
        send(ed, 258, 13, 1)
        self.assertTrue(text(ed).endswith("10. "))
        send(ed, 258, 13, 1)
        self.assertTrue(text(ed).endswith("ninth\r"))

    def test_glass_modes(self):
        self.launch()
        self.command(122)
        self.command(147)
        control=lambda i:user.GetDlgItem(self.main,i)
        self.command(715)
        self.assertEqual([text(control(i)) for i in range(720,725)],
                         ["Solid","Mica","Acrylic","Wallpaper only","Behind window"])
        self.assertFalse(user.IsWindowEnabled(control(730)))
        self.command(721)
        self.assertFalse(user.IsWindowEnabled(control(724)))
        self.command(722)
        self.assertTrue(user.IsWindowEnabled(control(724)))
        self.assertEqual([send(control(i),0x400,0,0) for i in range(730,736)],[70,30,60,40,32,40])
        for i in range(6):
            bar=control(730+i)
            self.assertTrue(visible(bar))
            send(bar,0x405,1,10+i)
            send(self.main,0x114,8,bar)
        self.assertEqual([send(control(i),0x400,0,0) for i in range(730,736)],list(range(10,16)))
        user.PostMessageW(self.main,0x111,724,0)
        dialog=wait_for("opt-in",lambda:self.window("#32770"))
        self.assertIn("screen",text(user.GetDlgItem(dialog,302)))
        send(dialog,0x111,2,0)
        self.command(107)
        self.assertEqual(text(self.editor()),"alpha")
        self.command(122)
        self.command(715)
        self.command(725)
        self.assertFalse(user.IsWindowEnabled(control(730)))
        self.assertEqual([send(control(i),0x400,0,0) for i in range(730,736)],[70,30,60,40,32,40])
        self.assertEqual(self.a.read_bytes(),b"alpha")

    def test_appearance(self):
        self.launch()
        self.command(122)
        self.command(147)
        control=lambda i:user.GetDlgItem(self.main,i)
        self.assertEqual([text(control(i)) for i in range(700,706)],
                         ["Striker Dark","Striker Light","Midnight","Graphite","Parchment","Forest"])
        self.assertFalse(visible(control(142)))
        def paper():
            return send(self.tree,0x111F,0,0)
        for i in range(700,706):
            self.assertTrue(visible(control(i)))
            self.command(i)
        self.command(702)
        midnight=paper()
        self.assertEqual(midnight,0x190d09)
        self.command(704)
        parchment=paper()
        self.assertEqual(parchment,0xd6e4eb)
        self.command(106)
        self.assertEqual(paper(),midnight)
        self.command(106)
        self.assertEqual(paper(),parchment)
        self.command(709)
        def prompt(i):
            wait_for("previous prompt closed",lambda:not self.window("#32770"))
            user.PostMessageW(self.main,0x111,i,0)
            def ready():
                hwnd=self.window("#32770")
                return hwnd if hwnd and visible(hwnd) and text(hwnd) else None
            return wait_for("theme dialog",ready)
        dialog=prompt(701)
        set_text(user.GetDlgItem(dialog,301),"#BAD")
        send(dialog,0x111,1,0)
        self.assertTrue(text(user.GetDlgItem(dialog,302)))
        set_text(user.GetDlgItem(dialog,301),"#DDEEFF")
        send(dialog,0x111,1,0)
        dialog=prompt(709)
        set_text(user.GetDlgItem(dialog,301),"Lake")
        send(dialog,0x111,1,0)
        wait_for("custom theme",lambda:text(control(700))=="Lake")
        self.assertEqual(paper(),0xffeedd)
        self.command(106)
        self.assertEqual(paper(),midnight)
        self.command(106)
        self.assertEqual(paper(),0xffeedd)
        dialog=prompt(712)
        send(dialog,0x111,1,0)
        wait_for("custom removed",lambda:text(control(700))=="Striker Dark")
        self.command(139)
        self.assertFalse(visible(control(700)))
        self.assertTrue(visible(control(142)))
        self.assertEqual(self.a.read_bytes(),b"alpha")

    def test_shortcut_scroll_record_cancel(self):
        self.launch()
        self.command(122)
        rows = user.GetDlgItem(self.main, 142)
        hint = user.GetDlgItem(self.main, 145)
        send(rows, 256, 0x23, 1)  # End
        user.PostMessageW(rows, 256, 0x71, 1)
        wait_for("F2 capture", lambda: "Esc cancels" in text(hint))
        user.PostMessageW(rows, 256, 27, 1)
        wait_for("cancel capture", lambda: "Double-click" in text(hint))
        send(rows, 256, 0x21, 1)  # Page Up
        send(rows, 0x203, 1, (14 << 16) | 30)
        wait_for("double-click capture", lambda: "Esc cancels" in text(hint))

    def test_settings_keys(self):
        self.launch()
        self.command(122)
        field, rows, hint, change, reset = (user.GetDlgItem(self.main,i) for i in (141,142,145,143,144))
        self.assertTrue(visible(rows))
        set_text(field, "highlight")
        self.assertEqual(text(rows),"Keyboard shortcuts (1)")
        self.command(143)
        with self.keyboard(rows) as keys:
            keys[0x11] = 0x80
            user.SetKeyboardState(keys)
            user.PostMessageW(rows,256,ord("B"),1)
            wait_for("shortcut conflict",lambda: "assigned to Toggle bold" in text(hint))
            self.assertFalse(user.IsWindowEnabled(reset))
            user.PostMessageW(rows,256,ord("H"),1)
            wait_for("shortcut assigned",lambda: user.IsWindowEnabled(reset))
        set_text(field,"Ctrl+H")
        self.assertEqual(text(rows),"Keyboard shortcuts (1)")
        self.command(144)
        self.assertFalse(user.IsWindowEnabled(reset))
        self.command(140)
        self.assertFalse(visible(rows))
        self.assertTrue(visible(user.GetDlgItem(self.main,123)))
        self.command(139)
        self.assertTrue(visible(rows))

    def test_hotkey_customization(self):
        self.launch()
        ed = self.editor()
        send(ed, 177, 0, -1)
        self.command(132)
        panel = child(self.main, None, "StrikerNote.Search", None)
        field = child(panel, None, "Edit", None)
        set_text(field, "highlight")
        user.PostMessageW(field, 256, 0x71, 1)
        wait_for("shortcut capture", lambda: not text(field))
        with self.keyboard(field) as keys:
            keys[0x11] = 0x80
            user.SetKeyboardState(keys)
            user.PostMessageW(field, 256, ord("H"), 1)
            results = child(panel, None, "StrikerNote.PanelList", None)
            wait_for("assigned", lambda: visible(results))
            user.PostMessageW(field, 256, 27, 1)
            wait_for("closed", lambda: not visible(panel))
            user.PostMessageW(ed, 256, ord("H"), 1)
            wait_for("custom highlight", lambda: text(ed) == "==alpha==")

    def test_editor_shortcut_and_find(self):
        self.launch()
        editor = self.editor()
        with self.keyboard(editor) as keys:
            keys[0x10] = keys[0x11] = 0x80  # Shift + Ctrl
            self.assertTrue(user.SetKeyboardState(keys))
            user.PostMessageW(editor, 256, ord("B"), 1)
            wait_for("Ctrl+Shift+B swallowed", lambda: not visible(self.surface))
            user.PostMessageW(editor, 256, ord("B"), 1)
            wait_for("sidebar did not reopen", lambda: visible(self.surface))
        self.command(118)
        field = user.GetDlgItem(self.main, 118)
        self.assertTrue(visible(field))
        set_text(field, "ph")
        self.command(121)
        send(editor, 258, ord("!"), 1)
        self.assertEqual(text(editor), "al!a")
        send(editor, 0x304, 0, 0)
        self.assertEqual(text(editor), "alpha")

    def test_reversed_selection_after_back(self):
        self.two_tabs()
        editor = self.editor()
        with self.keyboard(editor) as keys:
            keys[0x10] = 0x80
            self.assertTrue(user.SetKeyboardState(keys))
            send(editor, 177, 3, 3)
            send(editor, 256, 0x24, 1)  # Shift + Home, anchor stays at 3
            self.command(108)
            self.command(104)
            send(editor, 256, 0x23, 1)  # Shift + End should select only "ha"
        send(editor, 258, ord("!"), 1)
        self.assertEqual(text(editor), "alp!")

    def test_edit_commands_across_modes(self):
        self.a.write_bytes("**a**\n\u53f0\U0001f600".encode())
        self.launch()
        editor = self.editor()
        source = text(editor)
        for mode in ("Live Preview", "Source"):
            with self.subTest(mode=mode):
                send(editor, 177, 0, -1)
                send(editor, 0x300, 0, 0)  # cut
                self.assertEqual(text(editor), "")
                send(editor, 0x302, 0, 0)  # paste
                self.assertEqual(text(editor), source)
                self.command(103)
                send(editor, 0x304, 0, 0)  # undo paste after switching
                self.assertEqual(text(editor), "")
                send(editor, 0x454, 0, 0)  # EM_REDO
                self.assertEqual(text(editor), source)

    def test_unavailable_clipboard_prevents_cut(self):
        self.launch()
        editor = self.editor()
        send(editor, 177, 0, -1)
        self.assertTrue(user.OpenClipboard(None))
        try:
            send(editor, 0x300, 0, 0)
            self.assertEqual(text(editor), "alpha")
        finally:
            user.CloseClipboard()
        send(editor, 0x300, 0, 0)
        self.assertEqual(text(editor), "")
        send(editor, 0x304, 0, 0)
        self.assertEqual(text(editor), "alpha")

    def test_piece_tree_navigation_save_and_reopen(self):
        original = b"\xef\xbb\xbffirst second\r\nlast\nend"
        self.a.write_bytes(original)
        self.launch()
        editor = self.editor()
        with self.keyboard(editor) as keys:
            keys[0x11] = 0x80
            self.assertTrue(user.SetKeyboardState(keys))
            send(editor, 256, 0x27, 1)  # Ctrl+Right
            keys[0x10] = 0x80
            self.assertTrue(user.SetKeyboardState(keys))
            send(editor, 256, 0x27, 1)  # Ctrl+Shift+Right
        for unit in [0xD83D, 0xDE42, ord("e"), 0x301]:
            send(editor, 258, unit, 1)
        self.assertEqual(text(editor), "first \U0001f642e\u0301\rlast\rend")
        send(editor, 258, 8, 1)
        self.assertEqual(text(editor), "first \U0001f642\rlast\rend")
        send(editor, 256, 0x25, 1)  # Left over surrogate pair
        send(editor, 256, 0x2E, 1)  # Delete
        self.assertEqual(text(editor), "first \rlast\rend")
        send(editor, 0x304, 0, 0)
        expected = original.replace(b"second", "\U0001f642".encode())
        wait_for("autosave Unicode", lambda: not send(editor, 0xB8, 0, 0))
        self.assertEqual(self.a.read_bytes(), expected)
        self.command(107)
        self.assertFalse(visible(editor))
        self.shell_open(self.a)
        wait_for("reopened note", lambda: text(self.title) == "A")
        self.assertEqual(text(self.editor()), "first \U0001f642\rlast\rend")

    def test_composition_defers_external_reload(self):
        self.launch()
        editor = self.editor()
        for mode in ("Live Preview", "Source"):
            with self.subTest(mode=mode):
                before = text(editor)
                send(editor, 0x10D, 0, 0)  # WM_IME_STARTCOMPOSITION
                self.a.write_bytes(mode.encode())
                send(self.main, 0x113, 1, 0)  # refresh timer
                self.assertEqual(text(editor), before)
                send(editor, 0x10E, 0, 0)  # WM_IME_ENDCOMPOSITION
                send(self.main, 0x113, 1, 0)
                self.assertEqual(text(editor), mode)
                self.command(103)

    def test_undo_redo_shortcuts(self):
        self.launch()
        editor = self.editor()
        send(editor, 177, 0, 0)
        send(editor, 258, ord("!"), 1)
        with self.keyboard(editor) as keys:
            keys[0x11] = 0x80
            for redo in ("Z", "Y"):
                keys[0x10] = 0
                self.assertTrue(user.SetKeyboardState(keys))
                user.PostMessageW(editor, 256, ord("Z"), 1)
                wait_for("undo", lambda: text(editor) == "alpha")
                self.command(103)
                keys[0x10] = 0x80 if redo == "Z" else 0
                self.assertTrue(user.SetKeyboardState(keys))
                user.PostMessageW(editor, 256, ord(redo), 1)
                wait_for("redo", lambda: text(editor) == "!alpha")

    def test_selection_survives_modifier(self):
        self.launch()
        editor = self.editor()
        with self.keyboard(editor) as keys:
            keys[0x10] = 0x80
            self.assertTrue(user.SetKeyboardState(keys))
            send(editor, 177, 3, 3)
            send(editor, 256, 0x24, 1)  # Shift+Home
            send(editor, 256, 0x10, 1)  # press Shift again
            send(editor, 256, 0x23, 1)  # Shift+End
        send(editor, 258, ord("!"), 1)
        self.assertEqual(text(editor), "alp!")

    def test_overflow_tab_clip(self):
        for i in range(7):
            (self.root / f"N{i}.md").touch()
        self.launch(9)
        for i in range(9):
            self.click(i)
        self.click(0)
        dpi = user.GetDpiForWindow(self.main)
        def px(dip):
            return (dip * dpi + 48) // 96
        user.ShowWindow(self.main, 9)
        tabs = child(self.main, None, "StrikerNote.Tabs", None)
        self.assertTrue(tabs)
        for width in range(720, 921, 10):
            self.assertTrue(user.SetWindowPos(self.main, None, 0, 0, px(width), px(520), 0x14))
            r = w.RECT()
            self.assertTrue(user.GetWindowRect(tabs, c.byref(r)))
            def hit(x, y):
                return send(tabs, 0x84, 0, ((y & 65535) << 16) | (x & 65535))
            # The blank margin below + must never target a clipped tab.
            self.assertEqual(hit(r.right - px(18), r.bottom - px(2)), -1)
            self.assertEqual(hit(r.right - px(18), r.top + px(20)), 1)
            self.assertEqual(hit(r.left + px(30), r.top + px(20)), 1)
        self.assertEqual(text(self.title), "A")

    def test_empty_and_moved_branch(self):
        folder = self.root / "Folder"
        folder.mkdir()
        self.launch(3)
        self.click(0)
        time.sleep(.2)
        leaf = folder / "Leaf.md"
        leaf.write_bytes(b"from empty")
        wait_for("added to empty folder", lambda: self.count() == 4)
        self.click(0)
        time.sleep(.25)
        self.click(1)
        self.assertEqual(text(self.editor()), "from empty")
        leaf.rename(self.root / "Moved.md")
        wait_for("move to root", lambda: send(self.tree, 0x110A, 4, send(self.tree, 0x110A, 0, 0)) == 0)
        wait_for("move removed old row", lambda: self.count() == 4)
        self.click(3)
        self.assertEqual(text(self.title), "Moved")

    def test_nested_folder_reversal_and_vault_switch(self):
        nested = self.root / "Folder" / "Nested"
        nested.mkdir(parents=True)
        for n in range(300):
            (nested / f"{n}.md").touch()
        self.launch(3)
        self.click(0)
        wait_for("parent", lambda: self.count() == 4)
        time.sleep(.25)
        self.click(1)
        self.click(1)
        wait_for("nested cache", lambda: self.count() == 304)
        parent = send(self.tree, 0x110A, 0, 0)
        sub = send(self.tree, 0x110A, 4, parent)
        self.assertTrue(sub)
        self.assertFalse(send(self.tree, 0x1127, sub, 0x20) & 0x20)
        for i in range(24):
            pos = ((self.row + self.row // 2) << 16) | 60
            send(self.surface, 0x203 if i % 2 else 0x201, 1, pos)
            send(self.surface, 0x202, 0, pos)
            self.assertEqual(bool(send(self.tree, 0x1127, sub, 0x20) & 0x20), i % 2 == 0)
        with tempfile.TemporaryDirectory() as other:
            (Path(other) / "New.md").write_bytes(b"new vault")
            self.click(1)
            send(self.surface, 0x20A, (-120 << 16) & 0xFFFFFFFF, 0)
            self.shell_open(other)
            wait_for("vault switch", lambda: self.count() == 1)
            self.click(0)
            wait_for("new note", lambda: text(self.title) == "New")
            self.assertEqual(text(self.editor()), "new vault")
            self.assertEqual(self.count(), 1)

    @contextmanager
    def search_session(self, count):
        # Each session owns a fresh process. Keep the vault and cache between runs.
        app = Workspace()
        app.root, app.a = self.root, self.a
        try:
            app.launch(count)
            app.command(117)
            panel = child(app.main, None, "StrikerNote.Search", None)
            field = child(panel, None, "Edit", None)
            results = child(panel, None, "StrikerNote.PanelList", None)

            def expect(query, hits=1):
                if query:
                    set_text(field, query)
                wait_for("search " + query, lambda: visible(results) and
                         text(results) == f"Results ({hits})")
            yield app, expect
        finally:
            self.assertTrue(app.doCleanups())

    def test_persistent_search(self):
        with tempfile.TemporaryDirectory() as temp, patch.dict(os.environ, STRIKER_NOTE_TEST_CACHE=temp):
            cache = Path(temp)
            stable = self.root / "Stable.md"
            stable.write_bytes(b"# Heading\r\nstablemarker")
            dropped = self.root / "Dropped.md"
            dropped.write_bytes(b"commonmarker")
            self.b.write_bytes(b"commonmarker")
            with self.search_session(4) as (_, expect):
                expect("commonmarker", 2)
                expect("stablemarker")
            db, = cache.glob("*.sqlite3")
            self.assertGreater(db.stat().st_size, 0)

            # Change vault membership and edit a note of the same length offline.
            dropped.unlink()
            moved = stable.rename(self.root / "Moved.md")
            self.b.write_bytes(b"editedmarker")
            changed = self.b.stat().st_mtime_ns + 2_000_000_000
            os.utime(self.b, ns=(changed, changed))
            (self.root / "Added.md").write_bytes(b"commonmarker")
            with self.search_session(4) as (_, expect):
                expect("commonmarker")
                expect("editedmarker")
                expect("moved")
                expect("stablemarker")

            # Deny reads of an unchanged file. A rebuild from Markdown cannot
            # satisfy this query. Reusing its indexed text and heading can.
            handle = kernel.CreateFileW(str(moved), 0x80000000, 0, None, 3, 128, None)
            self.assertNotEqual(handle, c.c_void_p(-1).value)
            try:
                with self.search_session(4) as (_, expect):
                    expect("stablemarker")
                    self.b.write_bytes(b"stablemarker livechange")
                    expect("", 2)  # Existing query refreshes without typing again.
                    expect("livechange")
            finally:
                kernel.CloseHandle(handle)

            db.write_bytes(b"broken search cache")
            with self.search_session(4) as (_, expect):
                expect("stablemarker", 2)
            self.assertTrue(db.read_bytes().startswith(b"SQLite format 3"))

    def test_search_draft_overlay(self):
        with tempfile.TemporaryDirectory() as temp, patch.dict(os.environ, STRIKER_NOTE_TEST_CACHE=temp):
            self.b.write_bytes(b"alpha")
            with self.search_session(2) as (app, expect):
                expect("alpha", 2)
                send(app.editor(), 177, 0, -1)
                for ch in "draftneedle":
                    send(app.editor(), 258, ord(ch), 1)
                expect("draftneedle")
                expect("alpha", 1)
                self.assertEqual(self.a.read_bytes(), b"alpha")
            self.assertEqual(self.a.read_bytes(), b"draftneedle")
            with self.search_session(2) as (_, expect):
                expect("draftneedle")
                expect("alpha", 1)

    def test_search_cache_unavailable(self):
        with tempfile.TemporaryDirectory() as temp, patch.dict(os.environ, STRIKER_NOTE_TEST_CACHE=str(Path(temp) / "blocked")):
            (Path(temp) / "blocked").touch()
            with self.search_session(2) as (_, expect):
                expect("bravo")
        self.assertEqual(self.a.read_bytes(), b"alpha")

    def test_search_result_scroll_and_open(self):
        for i in range(32):
            (self.root / f"Project {i:02}.md").write_text(f"Body {i}")
        self.launch(34)
        self.command(117)
        panel = child(self.main, None, "StrikerNote.Search", None)
        field = child(panel, None, "Edit", None)
        results = child(panel, None, "StrikerNote.PanelList", None)
        set_text(field, "Project")
        wait_for("results", lambda: text(results) == "Results (32)")
        bounds = w.RECT()
        user.GetClientRect(results, c.byref(bounds))
        x = bounds.right - 4
        send(results, 0x201, 1, (4 << 16) | x)
        send(results, 0x200, 1, (bounds.bottom << 16) | x)
        send(results, 0x202, 0, (bounds.bottom << 16) | x)
        point = ((bounds.bottom-12) << 16) | 24
        send(results, 0x201, 1, point)
        send(results, 0x202, 0, point)
        send(results, 0x203, 1, point)
        wait_for("last result", lambda: text(self.title) == "Project 31")

    def test_search_recently_opened_first(self):
        self.launch()
        self.click(1)
        self.command(117)
        panel = child(self.main, None, "StrikerNote.Search", None)
        field = child(panel, None, "Edit", None)
        results = child(panel, None, "StrikerNote.PanelList", None)
        wait_for("recent notes", lambda: visible(results) and text(results) == "Results (2)")
        user.PostMessageW(field, 256, 13, 0)
        wait_for("open newest note", lambda: not visible(panel))
        self.assertEqual(text(self.title), "B")

    def test_search_and_root_converge(self):
        self.launch()
        new = self.root / "Quasarneedle.md"
        new.write_bytes(b"new")
        self.command(117)
        panel = child(self.main, None, "StrikerNote.Search", None)
        field = child(panel, None, "Edit", None)
        results = child(panel, None, "StrikerNote.PanelList", None)
        set_text(field, "quasarneedle")
        wait_for("new result", lambda: visible(results) and text(results) == "Results (1)")
        user.PostMessageW(field, 256, 13, 0)
        wait_for("open search hit", lambda: text(self.title) == "Quasarneedle")
        wait_for("sidebar missing new note", lambda: self.count() == 3)
        self.command(104)
        new.unlink()
        wait_for("removed note still listed", lambda: self.count() == 2)

    def test_new_tab_actions(self):
        self.launch()
        strip = child(self.main, None, "StrikerNote.Tabs", None)
        dpi = user.GetDpiForWindow(strip)
        send(strip, 0x202, 0, (round(22*dpi/96) << 16) | round(224*dpi/96))
        new = user.GetDlgItem(self.main, 129)
        go = user.GetDlgItem(self.main, 130)
        self.assertTrue(visible(new) and visible(go))
        self.assertEqual(self.count(), 2)
        self.click(1)
        self.assertEqual(text(self.title), "B")
        self.command(109)
        self.assertEqual(text(self.title), "A")
        self.command(128)
        send(go, 0xF5, 0, 0)
        panel = child(self.main, None, "StrikerNote.Search", None)
        self.assertTrue(visible(panel))
        field = child(panel, None, "Edit", None)
        results = child(panel, None, "StrikerNote.PanelList", None)
        set_text(field, "bravo")
        wait_for("search result", lambda: visible(results) and text(results) == "Results (1)")
        user.PostMessageW(field, 256, 13, 0)
        wait_for("search opened B", lambda: text(self.title) == "B")
        self.command(108)
        self.assertEqual(text(self.title), "A")
        (self.root / "Untitled.md").write_bytes(b"existing")
        self.command(128)
        send(new, 0xF5, 0, 0)
        self.assertEqual(text(self.title), "Untitled 1")
        self.assertEqual((self.root / "Untitled.md").read_bytes(), b"existing")
        self.assertEqual((self.root / "Untitled 1.md").read_bytes(), b"")
        self.command(107)
        self.assertEqual(text(self.title), "B")

    def test_blank_settings_navigation(self):
        self.launch()
        self.command(128)
        new = user.GetDlgItem(self.main, 129)
        self.command(122)
        self.assertFalse(visible(new))
        self.command(107)
        self.assertTrue(visible(new))
        self.command(128)
        self.click(1)
        self.assertEqual(text(self.title), "B")
        self.command(109)
        self.assertTrue(visible(new))
        self.command(107)
        self.assertEqual(text(self.title), "B")

    def test_collapse_at_minimum(self):
        self.launch()
        bar = child(self.main, None, "StrikerNote.SidebarSplitter", None)
        self.assertTrue(visible(bar))
        send(bar, 0x201, 1, 4)
        send(bar, 0x200, 1, (-180) & 65535)
        send(bar, 0x202, 0, (-180) & 65535)
        wait_for("drag collapse", lambda: not visible(self.surface))
        self.command(110)
        wait_for("sidebar restored", lambda: visible(bar) and visible(self.surface))
        self.assertEqual(text(self.editor()), "alpha")

    def test_reopen_loaded_folder(self):
        folder = self.root / "Folder"
        folder.mkdir()
        (folder / "First.md").write_bytes(b"one")
        self.launch(3)
        self.click(0)
        wait_for("first expansion", lambda: self.count() == 4)
        time.sleep(.25)
        self.click(0)
        (folder / "A new.md").write_bytes(b"two")
        time.sleep(.25)
        self.click(0)
        wait_for("stale folder", lambda: self.count() == 5)
        time.sleep(.25)
        self.click(1)
        self.assertEqual(text(self.editor()), "two")


if __name__ == "__main__":
    unittest.main(verbosity=2)
