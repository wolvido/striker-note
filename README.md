# Striker Note

Striker Note is a native Windows Markdown editor for local vaults. Its Win32 editor uses DirectWrite for text layout and Direct2D for drawing. Each tab owns a native UTF-16 piece tree. Undo and redo retain up to 512 groups of edits through shared tree nodes. Live Preview and the editor share a read-only text snapshot. Ordinary single-line edits reparse the affected line, while structural changes such as new code fences trigger a full Markdown pass.

[Download the latest Windows x64 installer](https://github.com/wolvido/striker-note/releases/latest/download/StrikerNoteSetup.exe)

## Use

- Open **Settings** using the gear beside the theme button. By default, Striker Note checks GitHub at most once every 24 hours while the app is open. Select **Updates** and choose **Download and install** to see download progress. After verification, Striker Note saves open notes and opens the interactive setup wizard.
- Click the vault name at the bottom left or run **Open vault** from the command palette. Click a folder once to expand or collapse it. Click a Markdown file once to open its tab, or select it and press **Enter**.
- Select a tab to switch notes, or use **Ctrl+Tab** and **Ctrl+Shift+Tab**. Close a tab with its **×** or **Ctrl+W**. Use **+** or **Ctrl+T** for a blank tab. Choose **New note** (**Ctrl+N**) to create a note in the vault, or **Go to file** to search the vault. Selecting a sidebar note fills the blank tab. **Ctrl+Shift+O** opens the Windows file picker. Unsaved changes and undo stay with each open tab. Use **Ctrl+Z** to undo and **Ctrl+Y** or **Ctrl+Shift+Z** to redo in either editor mode.
- Each note keeps up to 512 edit groups with a combined 32 MiB budget for text retained solely by undo and redo. Striker keeps the latest action reversible even if it exceeds that budget. **Alt+Left** returns through the last 256 locations in the current vault.
- Click the outlined pin on a note tab to pin it, or click the filled pin to unpin it. The same actions are available on right-click. The **×** closes the tab independently. Pins last for the lifetime of the tab. **Ctrl+W** and **Close tab** still close pinned tabs.
- Select the list icon beside the window controls to toggle **Outline**. Click a heading to jump to it. Use **Alt+Left** to return.
- Use **Ctrl+O** or the magnifying glass to search the vault. Type part of a title, a slightly misspelled title, or words you remember from the note. Results show a matching passage and its location. Use **↑** and **↓** to browse, **Enter** to open the selected result, and **Esc** to close search. An empty query shows recently opened notes.
- In **Settings → Keyboard shortcuts**, search by command or key. Select a row and choose **Change shortcut**, or double-click the row. The new binding saves immediately. Use **Restore default** to undo a reassignment.
- **Ctrl+P** opens the command palette. Type part of a command name, select it with the arrow keys and press **Enter**. To reassign a listed shortcut, select its command and press **F2**, then press **Ctrl** or **Ctrl+Shift** with a letter or digit. **Backspace** restores its default and **Esc** cancels. The palette shortcut and standard clipboard, selection and undo keys are reserved. Shortcuts are local to Striker.
- **Ctrl+B** toggles bold, **Ctrl+I** toggles italic, and **Ctrl+K** inserts a Markdown link. The palette also offers strikethrough, highlight and inline code. **Ctrl+,** opens Settings.
- Use **Ctrl+F** to find text in the current note. **Enter** and **Shift+Enter** cycle through matches, and **Esc** closes the search bar.
- The sidebar button or **Ctrl+Shift+B** toggles the file list. Light is the default. The footer sun or moon switches between your last light and dark themes.
- **Settings → Appearance → Window material** offers Solid, a subtle wallpaper-based Mica style, and Acrylic. Adjust sidebar, editor, tab bar and menu transparency separately. Blur radius and tint apply to the shared background.
- Acrylic starts with **Wallpaper only**. **Behind window** asks before sampling the area behind Striker locally on Windows 10 version 2004 or later. While enabled, Striker is excluded from supported screen captures and screen sharing. Sampling pauses when focus leaves the app, and minimizing releases the backdrop. No frames are written to disk or uploaded. On restart Acrylic returns to Wallpaper only.
- **Settings → Appearance** shows six presets. Select a card to apply it or choose **Customize** (**Edit** on narrow windows) to change the eight color swatches using #RRGGBB values. **Save as** creates a separate theme. The arrows browse additional pages. Use **Import** and **Export** to share JSON themes. Themes and preferences are local to the Windows user and leave vault files untouched.
- The top-left chevron hides or reopens the sidebar. Click the vault name in the footer to switch vaults.
- Drag a note or folder onto a folder to move it. Hover to open a closed folder, or right-click and choose **Move to…** to search vault folders. Drop on empty sidebar space or the vault name to move it to the root. Press **Esc** to cancel and close folders opened by hovering. For duplicate names, **Keep both** assigns a numbered name. Use **Undo** in the footer within nine seconds to reverse the latest move. Open tabs follow the move and Striker checks vault links in the background.
- Right-click editor text for Markdown links, **Format**, undo, redo and clipboard actions. **Insert** offers tables and properties at the caret. Table cells have **Row**, **Column** and **Align column** submenus. Right-click a tab to open a new tab or close the one you clicked.
- Right-click notes and folders for file operations including move, rename (**F2**), delete (**Del**), copying paths and showing the item in Explorer. Notes also support **Make a copy** and **Copy path → Copy internal link**. Right-click a folder to create a note or subfolder or search within it. Right-click empty space or the vault name to create items at the root.
- Drag the divider beside the file list to resize the sidebar. Drag to the minimum width to collapse it. Reopen it with the sidebar button or **Ctrl+Shift+B** to restore its previous width. The file tree and both editor modes use animated wheel scrolling when Windows animations are enabled.
- Striker Note saves edits to the original UTF-8 file after a brief pause. **Ctrl+S** requests a background save immediately. Each note has one write in progress at most. You can keep typing during saves. Closing or renaming a note waits for the latest revision. Switching tabs keeps pending saves and lock retries active. A red dot flags a tab with a save problem. Select it to see the reason.
- Edit the title above the note and press **Enter** to rename its Markdown file. **Esc** cancels the title edit. An open tab reserves its filename even if another app moves the file. Striker Note remembers the last vault and note in your Windows user settings.
- Use **Ctrl+E** to switch between Live Preview and Source. Live Preview formats ATX headings, basic emphasis, and inline code. Move the caret onto a line to reveal its Markdown. While you drag to select text, Live Preview keeps the formatting in place until you release the mouse button. Copy and save use the underlying Markdown.
- In Live Preview, backticks display inline code. Use a fenced block with a language label such as `csharp`, `rust`, `go`, `sql`, `bash`, `yaml`, or `toml` for syntax highlighting. Common language names and file extensions work as labels. Unrecognized languages display as plain monospace code.
- Right-click in the editor and choose **Insert table** to start with two columns. In Live Preview, click a cell to edit its Markdown in place. Long cells wrap. Right-click a cell to insert, move, delete or align columns, or to insert, move or delete body rows. **Ctrl+Z** undoes each operation.
- **Tab** and **Shift+Tab** move between cells. **Enter** moves down the same column. Tab at the last cell or Enter on the last row adds a row. **Shift+Enter** moves below the table. Pasting into a cell escapes literal pipes and converts line breaks to HTML break tags. Switch to Source to paste raw Markdown rows.
- Quotes and callouts can contain lists, tables, code fences, and other callouts. Click the chevron to toggle a foldable callout. The `+` and `-` in the source set its default state. Preview processes up to 16 nested levels.
- You can combine emphasis as in `**bold *and italic***`, escape punctuation with a backslash, and hide a single-line comment with `%%comment%%`. The comment stays in the Markdown file.
- Preview renders `~~strikethrough~~` and `==highlight==`. Use **Ctrl+click** or **Ctrl+Enter** on a named footnote such as `[^note]` to jump to its `[^note]:` definition. From the definition, the same action jumps to the first reference.
- Live Preview displays numbered lists and clickable task boxes. Press **Enter** at the end of a list item to continue it, or on an empty item to exit.
- A local image on its own line can use `![[media/photo.png]]` or `![photo](media/photo.png)`. Paths resolve from the note folder first, then the vault root. No remote images are downloaded. Windows decodes the first frame of supported PNG, JPEG, BMP, GIF and WebP files, up to 64 MiB and 80 megapixels.
- Inline `$x^2 + \pi$` uses a compact text preview. Standalone `$$…$$` equations support stacked fractions, square roots, superscripts, subscripts and common symbols. The two delimiters can also sit on separate lines. Unsupported formulas fall back to the text preview.
- In Live Preview, put a Mermaid diagram in a fenced `mermaid` block and move the caret outside it. Click the diagram to edit its Markdown. Examples include flowcharts with cycles and subgraphs, sequence, class, state, ER and pie diagrams. Ordinary flat flowcharts use a native C++ port of the [Pele layered layout and curve routing](https://github.com/obsidianmd/pele) with DirectWrite and Direct2D. This subset supports TD/TB, BT, LR and RL, solid and dotted connections, wrapped node text, branch labels, cycles and basic shapes. Subgraphs, self-loops, styling, other diagram families and graphs beyond the native limits (160 nodes, 300 edges or 2,000 layout vertices) use the fallback renderer. [Pele license](licenses/Pele.txt). The bundled [mermaid-rs-renderer 0.3.1](https://github.com/1jehuang/mermaid-rs-renderer/tree/v0.3.1) runs offline and can differ from Mermaid.js in syntax and layout. It receives the block through a pipe and writes a temporary PNG that Striker deletes after decoding. Unclosed blocks, blocks over 65,536 UTF-16 units and failed renders stay editable as code. Each fallback render has a five-second timeout and a 384 MiB process limit. Display equations retain their 1,024-character limit.

````markdown
```mermaid
sequenceDiagram
    Alice->>Bob: Ready?
    Bob-->>Alice: Yes!
```
````

- Unordered lists, blockquotes, and tag-only lines render as bullets, inset quotes, and tag chips in Live Preview. Click them to edit their Markdown.
- Put `___`, `***`, or `---` on a line to draw a divider in Live Preview. Leave a blank line before `---` when it follows a paragraph, because dashes directly below text may make a heading.
- Set an image width with `![[photo.png|300]]` or specify both dimensions with `![alt|300x200](photo.png)`. The preview fits images within the available width and a maximum height of 520 pixels.
- Click the chevron to the left of a heading or parent list item in Live Preview to collapse or expand it. Nested folds keep their state while the parent is closed. Fold state stays in the open tab.
- Drop local images or PDFs into the editor, or paste files or a screenshot with **Ctrl+V**. Files already in the vault are linked in place. Other files are copied into the vault, using the attachment folder configured in Obsidian when present. Right-click a rendered image and choose **Default width for new images** to set the default for future insertions.
- Use `![[drawing.svg]]` for a static SVG preview. Use `![[book.pdf]]` for page one or `![[book.pdf#page=3]]` for page three. These are single-page previews. The local attachment limit is 64 MiB.
- Click a rendered wikilink, local note link or HTTP(S) link to open it. Click the very edge of the label to edit. **Ctrl+click** and **Ctrl+Enter** also follow links. Try `[Read more](My%20Note.md#Details)` or `[[My Note#^example]]` for a paragraph ending in `^example`. Use **Alt+Left** and **Alt+Right** or the mouse Back and Forward buttons to revisit notes with their caret and scroll positions.
- You can also pass a vault folder or a Markdown file to `StrikerNote.exe` as its first argument.

The open note reloads when a disk edit is detected and the editor is clean. Saving compares the disk contents against the version originally opened. If they differ, the editor keeps your unsaved text and reports the conflict. Edit the same note in one app at a time because this check does not coordinate simultaneous writes across applications.

The sidebar, search and wikilinks use one catalog of Markdown files. Striker watches for name and content changes and refreshes the catalog when you open search. Folders starting with a dot and Windows reparse points are excluded. A failed directory read keeps its last known listing.

Search builds a local SQLite index in `%LOCALAPPDATA%\Striker Note\Search` on first use of a vault. The cache contains **unencrypted copies of saved note text**, headings and paths. Unsaved drafts are searched in memory. On later launches Striker checks names, modification times and sizes and reindexes changes in the background. Edits that preserve both size and modification time can go undetected. To clear all search data or force a rebuild, close Striker and remove that Search folder. The original Markdown files stay in the vault. If local storage is unavailable, search runs without a persistent index.

Type `[[` to suggest notes from the current vault. Type part of a title or folder path, then use **↑** and **↓** to choose a note. Press **Enter** or **Tab** to insert it, click a suggestion, or press **Esc** to dismiss. The menu shows up to seven matches. Type `[[Note#` to complete a heading or `[[Note#^` for existing block IDs. Omit the note name to search the current note.

Wikilinks support display aliases, folder paths, and headings, including a heading in the current note. A bare filename checks the current note’s folder first. Use a folder path if multiple notes elsewhere share the name. Lookup runs on demand in the background. Missing links leave the current note open.

Renaming a title in Striker automatically updates matching wikilinks, note embeds and local Markdown links in the vault. Striker keeps aliases and heading or block references. It leaves ambiguous targets alone and adds a vault path if the new title would point to the wrong file. Open drafts use normal undo and autosave. Closed files are checked and saved individually in the background. A warning reports skipped files if a write fails or a file changes during the scan. Renames made in other apps do not trigger this operation.

In Live Preview, put `![[Note]]`, `![[Note#Heading]]` or `![[Note#^block-id]]` on its own line to display a whole note, section or block. Click the header to open the source, or click the preview body to edit the reference. The preview follows changes to the source, including unsaved edits in another tab. Only the reference is saved in the host note.

Embedded content is read-only. Tables appear as text rows and nested embeds stay as references to prevent circular expansion. Markdown inside fenced code blocks stays literal. Reading view is future work.

## Properties and tags

Right-click in a note and choose **Add property**, or use the command palette with **Ctrl+P**. Enter the key, press **Tab**, then type the value. The panel edits YAML frontmatter at the top of the Markdown file. Click a checkbox to toggle a plain `true` or `false` value. Dates and other scalar values are editable text. Use Source for complex YAML, including nested objects and multiline strings.

In **Ctrl+O**, search for `[status]` to find notes with that field or `[status:in progress]` to match a value. Property search supports top-level fields and simple lists. Inline tags like `#projects/striker` and tags in a YAML `tags` list are searchable together. Type `#` in a note for suggestions. **Ctrl+click** a tag to search for it.

Choose **Explore tags** in the command palette, or enter `#` in search. Parent counts include notes with nested tags. Select a tag and press **Enter** to browse matching notes. Press **F2** to rename the selected tag, type the replacement after the arrow, then press **Enter** and review the confirmation. This also renames descendants. Closed notes are saved individually, so a vault-wide rename has no single undo.

## Build

On Windows, use CMake with a C++20 compiler, a Windows resource compiler, and Python 3 to generate lexer settings. The first configuration downloads a pinned SciTE source archive for its native Lexilla library and language settings. CMake also downloads the pinned x64 Mermaid helper and copies it beside the editor. Keep both executables together. The installer includes the helper and its MSVC runtime. [Mermaid renderer license](licenses/mermaid-rs-renderer.txt). The installed editor highlights code offline. [Third-party license](licenses/Scintilla.txt)

```powershell
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure --no-tests=error
.\build\Release\StrikerNote.exe
```

CTest runs the parser, sidebar, document and vault checks along with Windows interaction tests. The latter use a separate desktop, temporary vaults and isolated app instances. They leave your preferences and open notes alone.

Use MSVC with a modern Windows SDK and C++/WinRT for releases. The alternate LLVM-MinGW build supports SVG but lacks Windows PDF previews and uses the vault root for new attachments. Select its `clang++.exe` as `CMAKE_CXX_COMPILER` and `llvm-windres.exe` as `CMAKE_RC_COMPILER`.

## Release

Build releases locally on Windows with PowerShell 7 and Inno Setup 6. From the repository root, use the configured x64 Release build directory. The script builds the app, runs the regression tests and writes the installer and SHA-256 update metadata to `build/local-release`.

```powershell
.\installer\Release.ps1 -Build build
```

The default release directory is `build/native`. Pass `-Build` for a different configured directory. Use `-Compiler` to specify a custom path to ISCC.exe.

To publish, set the version in `CMakeLists.txt`, commit the changes and push the matching `vMAJOR.MINOR.PATCH` tag. Run the same command with `-Publish`. It uses Git's GitHub credentials to upload both files to a draft GitHub Release and checks their hashes before making it public. Pushing a tag alone does not publish an update.
