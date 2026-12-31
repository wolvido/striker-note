# Striker Note roadmap

These are candidates after v1.0.0, not release commitments.

## Android editor follow-up (deferred)

- First address autosave. Capturing a 10 MiB snapshot on the UI thread took
  34–164 ms in the Android 17 emulator. Give immutable revisions safe ownership
  across worker lifetimes before moving serialization off the UI thread.
- Profile long paragraphs and bulk pastes, then verify scrolling deadlines and
  keyboard behavior on a physical phone. Keep the EditText comparison fixture.

## Current focus

Review the search panel's visual hierarchy while keeping its search and preview workflow.

## Very high priority

- Local version history with preview and restore, including after restarting.
- Side-by-side conflict resolution for notes edited outside Striker.

## High priority

- Bookmarks and pinned notes.
- Split-pane editing.
- Note outline with heading navigation.

## Medium priority

- Templates and daily notes.
- Backlinks and outgoing links panel.
- Distraction-free writing mode.
- Investigate GPU capture, GPU blur and change-driven rendering for glass. Evaluate the architecture before implementing.

## Later

- Plugin architecture.
