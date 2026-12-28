# Window material rendering audit

## Findings

The note surface and sidebar own separate Direct2D targets. Tabs, buttons, the title edit control, scroll rails and footer use Win32 drawing. Windows positions and navigates owner-drawn popup menus. Previously only two surfaces used transparency. Their backgrounds depended on a fixed 40 by 24 wallpaper thumbnail or system blur. Windows 10 build 19045 accepted the blur request with transparency disabled but the pixels did not respond to changes behind the window. Falling back to unblurred content made text difficult to read.

Whole-window alpha would also fade foreground content. Replacing the editor, menu navigation and input controls with a single new renderer would still leave the background-source problem unsolved. The chosen boundary is one shared backdrop frame beneath existing foreground renderers.

## Implementation

- Solid needs no worker. Mica is a subdued wallpaper treatment. Acrylic uses wallpaper or an explicitly enabled live source. These are app-rendered styles.
- The wallpaper path decodes the configured desktop picture through WIC and center-crops it to the main monitor containing the window. It does not reproduce per-monitor wallpaper assignments, spanning or tiling.
- Live mode requests Windows capture exclusion for the app, then samples the client rectangle locally while Striker is foreground. It pauses during menus and window moves. Minimize, switching away from live mode and shutdown release the worker. The source choice is session-only. Screen-sharing tools that honor capture exclusion will omit Striker.
- One CPU worker downsamples according to blur radius and runs separable sliding box filters. It publishes the latest completed frame to the UI thread. A static live scene still incurs sampling and comparison. The worker waits 42 ms between live samples, independently of scrolling. This is not a display-rate video mirror.
- Direct2D caches device-local bitmaps. GDI uses a shared DIB. Both map the frame from screen coordinates before drawing foreground text and icons. Menu rows sample the same backdrop as the window. They do not capture or blur the text of the note. Text selection and tab highlights use alpha overlays.
- Popup positioning and native input remain with Windows. Controls and dialogs outside the material surfaces can remain solid.

## Validation and limits

On Windows 10 build 19045 a controlled test window changed the sampled background from gray to white. A sharp boundary measured 160 at 32 px blur and 105 at zero at the same pixel. A stationary test did not produce a feedback loop. Visual checks covered the Midnight settings panel, note, sidebar, tabs and context menu. The workspace test exercises individual slider values, cancelling the live prompt, defaults and preserving note content.

Multi-monitor alignment, sustained CPU load on large displays, remote desktops and screen-sharing products have not been benchmarked. The CPU blur and full-window invalidation on changed frames are the main costs to profile before increasing the live sample rate.

## Scrolling side panels

The vault tree and each PanelList own a SidebarLayout and SidebarView. Use PanelList for flat selections such as search results, command palette entries, and keyboard shortcuts, as well as indented headings in the outline. PanelList handles input, viewport and selection. Its owner supplies labels, row details and activation behavior. The application frame clock advances both. The view paints the stationary backdrop, visible rows and scrollbar in one Direct2D draw. Hit testing and the thumb use the same layout as the rows. File handles, drag ancestry and note positions stay out of the renderer.

For future scrollable glass panels, check this design before introducing a native scrolling control. Test with enough rows to overflow. Compare intermediate wheel frames, sample the uncovered backdrop, drag the thumb to both ends and verify the row selected after scrolling. Check both light and dark materials.
