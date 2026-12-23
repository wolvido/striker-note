# Striker Note 0.17.0 memory audit

Release build d88a33c. Synthetic vaults only. No application changes.

## Visible Windows desktop

A separate ephemeral process opened 13 small notes, each with 70 repetitions of a heading and bold text. Each tab was activated and allowed to paint. Sampled Windows process private bytes, thread count and GPU Process Memory Total Committed summed over this PID's adapter instances. GPU commitment is not physical VRAM usage. Do not add these columns together.

| Active plus background notes | Private MiB | GPU committed MiB | Threads |
| --- | ---: | ---: | ---: |
| 1 | 84.3 | 56.1 | 24 |
| 5 | 192.2 | 185.7 | 57 |
| 9 | 296.8 | 314.3 | 89 |
| 13 | 403.8 | 443.4 | 121 |
| 1 after closing 12 | 353.1 | 56.0 | 25 |
| 1 after 30 seconds idle | 92.7 | 56.0 | 26 |

In a separate three-round run, peaks were 443–444 MiB GPU commitment and 120 threads. After each close cycle the counters returned to 56 MiB and 24 threads. Private bytes were still 338–353 MiB shortly after closing. Delayed reclamation explains much of the apparent growth. No allocation trace identifies the small residual.

Each Document owns an EditorView. EditorView::create creates a D2D factory per view and createTarget allocates a window-sized target and brushes. App::activate hides the old view while retaining its graphics resources. This is strong evidence for per-view cost. Exact driver and allocator attribution remains unverified.

**Priority 1.** Give the visible pane ownership of rendering resources. Keep document text, selection, undo, scroll anchor and layout state separate. Compare a shared rendering context against a single reusable editor surface. Verify GPU commitment and thread count with the same visible-window ladder and check rapid switching, caret, IME, undo, DPI changes and device loss. Avoid reallocating full render targets on every switch.

## Isolated checks

Run python -B tests/memory_soak.py build/cmake/StrikerNote.exe from the repo root. Uses the existing test harness, private desktop and clipboard. No GPU counter was available for this process. These results cannot predict visible tab cost.

- 20 batches of 100 note opens and closes returned to 18.9 MiB private at the end, 138 handles, 20 GDI and 53 USER objects. Initial reading was 19.6 MiB, 138, 20 and 52.
- 2,000 edits with undo, 200 sidebar toggles and wheel inputs on a Markdown document ended at 18.9 MiB. Handles increased to 142 then stayed stable during editing.
- 12 alternations between synthetic vaults of 1,000 and 1,001 files ended at 5.9 MiB, 143 handles, 20 GDI and 52 USER objects. These samples cover switching, not a guarantee of fully indexed vaults.
- Repeated 64 pastes of 540,000 bytes followed by deletion. Private memory rose from 16.6 to 90.5 MiB even after saving the empty note. After 520 separate edits pushed the older revisions out, it fell to 21.8 MiB and after closing to 16.5 MiB.

**Priority 2.** TextBuffer limits undo to 512 entries. Shared piece-tree roots can still retain large backing strings. Budget retained bytes across undo and redo, counting shared storage once. Preserve normal typing groups and document the policy for very large edits.

**Priority 3.** Workspace::remember appends navigation entries with no cap until Back or reset. Entries retain paths and positions only. Workspace::add also walks history on open. Bound the history and verify reopen, rename and Back behavior.

Catalog, search, link and update workers are owned jthreads. DocumentSession transfers save job ownership to a pool callback with cleanup on submission failure. No obvious orphaned ownership found in those paths. The updater was disabled during ephemeral tests. These are short lifecycle checks, not a heap leak detector or an hours-long soak. No claim of zero leaks.

## Follow-up with shared editor surface

The local build now shares one native child, DirectWrite formats, Direct2D factory, render target and brushes across note tabs. Search uses a second independent pane. Switching clears cached drawing effects while retaining document measurements, selections, history and scroll anchors. A workspace regression test verifies that two notes share one child and recover their own scroll position and undo state.

The same synthetic notes and Windows GPU counters produced these readings on the same machine.

| Notes | Private MiB | GPU committed MiB | Threads |
| --- | ---: | ---: | ---: |
| 1 | 84.0 | 56.4 | 24 |
| 5 | 84.5 | 56.5 | 24 |
| 9 | 84.8 | 56.2 | 24 |
| 13 | 84.9 | 56.2 | 24 |
| 1 after closing 12 | 83.9 | 56.2 | 24 |
| 1 after 30 seconds idle | 84.0 | 56.2 | 26 |

Comparison at 13 notes shows 318.8 MiB lower private consumption and 387.2 MiB lower GPU commitment. Thread count remained flat across tab opens. The two extra threads sampled after idle remain unattributed. Private bytes still depend on document size, edit history and layout state.

The six CTest suites and five editor stress tests passed. The stress test measured a 0.26 ms median synchronous tab switch over 603 switches. This excludes frame presentation. Mixed-monitor DPI transitions, forced device loss and live IME input were not exercised. The undo and navigation history work remains separate.

## Follow-up with bounded history

Each buffer accounts for the capacity of unique backing strings still reachable from its piece trees. A backing shared with the live text is excluded from the history budget. A separate save snapshot can outlive the tree. The budget excludes tree metadata, snapshots and active document storage. It applies per note. Older states are evicted from the more distant end of the undo/redo timeline, always preserving the immediate inverse. The editor also retains the 512-group ceiling.

In the same isolated 64-cycle test, process private memory measured 16.5 MiB initially, 38.7 after 16 cycles, 52.6 after 32, 52.3 after 48, and 52.2 after 64 and after saving. Closing returned the process to 16.2 MiB. The previous shared-surface build measured 89.8 MiB after 64 cycles.

Back history now stores at most 256 locations. The workspace regression test makes 260 navigations, checks each of 256 Back operations, then verifies that another Back has no effect.
