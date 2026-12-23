"""Opt-in isolated resource soak. Pass the Release executable as argv[1]."""
import os
from pathlib import Path
import tempfile
import time
import unittest

from editor_stress import resources, ui, send


class Memory(unittest.TestCase):
    def setUp(self):
        self.app = ui.Workspace()
        self.app.setUp()
        self.addCleanup(lambda: self.assertTrue(self.app.doCleanups()))
        os.environ["STRIKER_NOTE_TEST_CACHE"] = str(self.app.root / ".cache")
        print("pid phase cycle privateMiB handles GDI USER", flush=True)

    def sample(self, phase, cycle):
        time.sleep(.65)
        print(self.app.app.pid, phase, cycle, *resources(self.app), flush=True)

    def test_undo_retention(self):
        a = self.app
        a.b.write_bytes(b"sample paragraph with text\n" * 20000)
        a.two_tabs()
        a.command(108)
        send(a.editor(), 177, 0, -1)
        send(a.editor(), 0x301, 0, 0)
        a.command(108)
        ed = a.editor()
        self.sample("paste_start", 0)
        for i in range(64):
            send(ed, 177, 0, -1)
            send(ed, 0x302, 0, 0)
            self.assertGreater(send(ed, 14, 0, 0), 500000)
            send(ed, 177, 0, -1)
            send(ed, 0x303, 0, 0)
            self.assertEqual(send(ed, 14, 0, 0), 0)
            if (i+1) % 16 == 0:
                self.sample("deleted", i+1)
        a.command(102)
        ui.wait_for("empty saved", lambda: a.a.read_bytes() == b"")
        self.sample("saved", 64)
        for i in range(520):
            send(ed, 177, 0, 0)
            send(ed, 258, ord("z"), 1)
        self.sample("after_eviction", 520)
        a.command(107)
        self.assertEqual(ui.text(a.title), "B")
        self.sample("after_close", 0)

    def test_lifecycle(self):
        a = self.app
        body = b"# Heading\n**bold** [link](dest)\n\n~~~css\na { color: red; }\n~~~\n"
        a.a.write_bytes(body * 4000)
        paths = [a.root / f"small{i}.md" for i in range(100)]
        for p in paths:
            p.write_bytes(body * 4)
        a.launch(102)
        self.sample("baseline", 0)
        for cycle in range(20):
            for p in paths:
                a.shell_open(p)
                self.assertEqual(ui.text(a.title), p.stem)
            if cycle % 4 == 0:
                self.sample("open", cycle)
            for p in paths:
                a.command(107)
            self.assertEqual(ui.text(a.title), "A")
            self.sample("closed", cycle)
        ed = a.editor()
        for cycle in range(10):
            for i in range(200):
                send(ed, 177, 0, 0)
                send(ed, 258, ord("x"), 1)
                send(ed, 0x304, 0, 0)
            self.assertEqual(ui.text(ed)[:9], "# Heading")
            for i in range(20):
                a.command(110)
                send(ed, 0x20A, ((120 if i >= 10 else -120) << 16) & 0xffffffff, 0)
                time.sleep(.035)
            self.sample("edit_resize_scroll", cycle)
        with tempfile.TemporaryDirectory() as other:
            roots = [Path(other)/str(i) for i in range(2)]
            for i, root in enumerate(roots):
                root.mkdir()
                for j in range(1000+i):
                    (root/f"{j}.md").write_bytes(body*16)
            for cycle in range(12):
                a.shell_open(roots[cycle%2])
                ui.wait_for("switch", lambda: a.count() == 1000+cycle%2, timeout=15)
                self.sample("vault", cycle)
            time.sleep(5)
            self.sample("idle", 0)
            a.shell_open(a.root)
            ui.wait_for("return", lambda: a.count() == 102)


if __name__ == "__main__":
    unittest.main()
