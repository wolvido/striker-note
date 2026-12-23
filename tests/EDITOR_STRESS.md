# Editor reliability and latency checks

Run from the repository root after a Windows release build. Adjust the build directory if needed.

```powershell
ctest --test-dir build/cmake --output-on-failure
python -B tests/editor_stress.py build/cmake/StrikerNote.exe
& build/cmake/EditorLayoutTests.exe --profile
```

The Python runner uses a private window station, clipboard, ephemeral app sessions and synthetic vaults. Its timing samples measure synchronous message handling. They exclude time to display the resulting frame. Use an otherwise idle machine for comparisons. The isolated layout test exercises the real DirectWrite layout code with no vault, save, search or paint activity.

## Findings from the local release build

- Continuous input crossed the autosave deadline and the final file matched the submitted characters. In the overlap test the external file survived and the unsaved buffer remained available. This tests one ordering. Another writer could still modify the file after the comparison in writeNote and before ReplaceFileW.
- A 2,176,200-byte paste including tables and CSS fences survived a save and undo. The paste itself occupied the UI thread for about 70 ms. The runner also verifies 250 consecutive undos and redos. EditorLayoutTests compares 160 edits to tables, fences and their contents against a fresh parse and layout.
- Three rounds of 200 small tabs retained each caret across switching. Process handles, GDI and USER object counts stabilized after the first round. This does not establish a bound on memory usage. Workspace::remember retains navigation entries until Back consumes them or the vault resets. Workspace::add scans the history when opening a document.
- With about 3.9 million characters in each document, median layout slices measured 2.19 ms at 120 characters per line, 12.57 ms at 65,000 and 23.65 ms at 130,000. These are synthetic observations on this machine. They demonstrate a cause of long UI stalls without attributing every earlier spike to layout.

## Follow-up work after 0.16.0

1. Move offscreen measurement off the UI thread and verify scroll anchoring.
2. Profile the clipboard, parsing and layout stages of large pastes.
3. Bound navigation history and measure memory over longer sessions.

## Design consequence

EditorView::layoutSlice checks its two-millisecond deadline between rows. A single wrapped row can consume an entire frame or more. positionRows can also traverse the remaining rows outside the deadline. Shortening the timer cannot bound those costs. Prioritize offscreen measurement using immutable inputs, reject results for obsolete text or viewport widths, and keep visible geometry, hit testing and scroll anchoring consistent. Repeat the isolated profile and the application stress checks after changing layout. Track bulk paste and history growth separately.
