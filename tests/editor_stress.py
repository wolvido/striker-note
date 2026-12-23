"""Opt-in release stress checks. Run python -B tests/editor_stress.py <StrikerNote.exe>."""
import ctypes as c
from ctypes import wintypes as w
import os
import statistics
import time
import unittest

import workspace_test as ui

send = ui.send
now = time.perf_counter


def stats(label, values):
    values = sorted(values)
    print(f"{label}: n={len(values)} median={statistics.median(values):.2f} "
          f"p95={values[int(len(values)*.95)]:.2f} max={values[-1]:.2f} ms", flush=True)


def resources(app):
    handle = w.HANDLE(app.app.process)
    counters = (c.c_size_t * 10)()
    counters[0] = c.sizeof(counters)
    count = w.DWORD()
    if not c.WinDLL("psapi").GetProcessMemoryInfo(handle, c.byref(counters), c.sizeof(counters)):
        raise c.WinError()
    if not ui.kernel.GetProcessHandleCount(handle, c.byref(count)):
        raise c.WinError()
    return (round(counters[9] / 1048576, 1), count.value,
            ui.user.GetGuiResources(handle, 0), ui.user.GetGuiResources(handle, 1))


class Stress(unittest.TestCase):
    def setUp(self):
        self.app = ui.Workspace()
        self.app.setUp()
        self.addCleanup(lambda: self.assertTrue(self.app.doCleanups()))
        os.environ["STRIKER_NOTE_TEST_CACHE"] = str(self.app.root / ".cache")

    def test_tabs(self):
        a = self.app
        paths = [a.root / f"tab{i:03}.md" for i in range(200)]
        for p in paths:
            p.write_text(p.stem, encoding="utf8")
        a.launch(len(paths) + 2)
        time.sleep(.4)
        print("private MiB, handles, GDI, USER", resources(a))
        samples = []
        for cycle in range(3):
            for i, p in enumerate(paths):
                a.shell_open(p)
                ui.wait_for("open", lambda: ui.text(a.title) == p.stem)
                pos = i % 6
                send(a.editor(), 177, pos, pos)
            print("open", cycle, resources(a), flush=True)
            for p in [a.a] + paths:
                start = now()
                a.command(108)
                samples.append(1000*(now()-start))
                self.assertEqual(ui.text(a.title), p.stem)
                if p != a.a:
                    editor = a.editor()
                    self.assertEqual(ui.text(editor), p.stem)
                    # Exercise the selection via character input. Custom EM_*
                    # messages with pointer arguments cannot cross processes.
                    pos = int(p.stem[3:]) % 6
                    send(editor, 258, ord("!"), 1)
                    self.assertEqual(ui.text(editor), p.stem[:pos] + "!" + p.stem[pos:])
                    send(editor, 0x304, 0, 0)
                    self.assertEqual(ui.text(editor), p.stem)
            for _ in paths:
                a.command(107)
            self.assertEqual(ui.text(a.title), "A")
            time.sleep(.4)
            samples_after = resources(a)
            print("closed", cycle, samples_after, flush=True)
            if not cycle:
                baseline = samples_after
        stats("switch", samples)
        for first, last in zip(baseline[1:], samples_after[1:]):
            self.assertLessEqual(last, first + 8)

    def test_typing(self):
        a = self.app
        data = b"head\n" + b"body with **markup** and words\n" * 30000
        a.a.write_bytes(data)
        a.launch()
        ed = a.editor()
        times = []
        start = now()
        letters = bytearray()
        while now() - start < 4.6:
            key = 97 + len(letters) % 26
            letters.append(key)
            t = now()
            send(ed, 258, key, 1)
            times.append(1000*(now()-t))
            time.sleep(.009)
            if len(letters) % 50 == 0:
                disk = a.a.read_bytes()
                self.assertTrue(disk.endswith(data) and letters.startswith(disk[:-len(data)]))
                if now() - start > 3:
                    self.assertGreater(len(disk), len(data))
        ui.wait_for("autosave", lambda: not send(ed, 0xB8, 0, 0))
        self.assertEqual(a.a.read_bytes(), letters + data)
        stats("typing", times)

    def test_conflict(self):
        a = self.app
        a.a.write_bytes(b"one short row per line\n" * 150000)
        a.launch()
        ed = a.editor()
        send(ed, 258, ord("Z"), 1)
        a.command(102)
        self.assertTrue(send(ed, 0xB8, 0, 0))
        a.a.write_bytes(b"external")
        ui.wait_for("conflict", lambda: "changed on disk" in ui.text(a.feedback))
        self.assertEqual(a.a.read_bytes(), b"external")
        self.assertTrue(ui.text(ed).startswith("Zone short row"))
        self.assertTrue(send(ed, 0xB8, 0, 0))
        ui.user.PostMessageW(a.main, 0x111, 107, 0)
        prompt = ui.wait_for("discard synthetic note", lambda: a.window("#32770"))
        send(prompt, 0x111, 6, 0)
        ui.wait_for("closed", lambda: not ui.visible(ed))
        self.assertEqual(a.a.read_bytes(), b"external")

    def test_layout_latency(self):
        a = self.app
        a.launch()
        for width in (120, 65000):
            p = a.root / f"width{width}.md"
            p.write_bytes(b"intro\n" + (b"a" * width + b"\n") * (3900000 // width))
            time.sleep(.8)
            for phase in ("idle", "save"):
                a.shell_open(p)
                ui.wait_for("opened", lambda: ui.text(a.title) == p.stem)
                ed = a.editor()
                if phase == "save":
                    send(ed, 258, ord("z"), 1)
                    a.command(102)
                times = []
                start = now()
                while now() - start < 1.2:
                    t = now()
                    send(ed, 14, 0, 0)
                    times.append(1000*(now()-t))
                    time.sleep(.002)
                stats(f"width {width} {phase}", times)
                a.command(107)

    def test_paste(self):
        a = self.app
        body = (b"paragraph with **bold** and more words\n" * 20 +
                b"\nA | B\n--- | ---\n1 | 2\n\n~~~css\nbody { color: red; }\n~~~\n\n") * 2600
        a.b.write_bytes(body)
        a.two_tabs()
        a.command(108)
        send(a.editor(), 177, 0, -1)
        send(a.editor(), 0x301, 0, 0)
        a.command(108)
        ed = a.editor()
        send(ed, 177, 0, -1)
        t = now()
        send(ed, 0x302, 0, 0)
        print("paste bytes, ms", len(body), round(1000*(now()-t), 2))
        a.command(102)
        ui.wait_for("paste save", lambda: not send(ed, 0xB8, 0, 0))
        self.assertEqual(a.a.read_bytes(), body)
        send(ed, 0x304, 0, 0)
        self.assertEqual(ui.text(ed), "alpha")
        for i in range(250):
            send(ed, 177, i, i)
            send(ed, 258, 97 + i % 26, 1)
        expected = ui.text(ed)
        for _ in range(250):
            send(ed, 0x304, 0, 0)
        self.assertEqual(ui.text(ed), "alpha")
        for _ in range(250):
            send(ed, 0x454, 0, 0)
        self.assertEqual(ui.text(ed), expected)


if __name__ == "__main__":
    unittest.main(verbosity=2)
