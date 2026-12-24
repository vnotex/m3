# m3

<img src="pics/m3.png" alt="m3 logo" width="180">

**Mind Map in Markdown**

A C++17 mind-map library with a public C API and an optional Qt Widgets editor. Use the Qt-free core in your application, or embed the editor to work with maps visually.

<img width="3256" height="2010" alt="image" src="https://github.com/user-attachments/assets/7049e2a1-a4a4-4108-9d99-809959c9fd71" />

## Features

- **Structured maps:** a main tree and independent orphan trees, ordered node hierarchies, cross-links, notes, hyperlinks, tags, icons and styles.
- **Portable documents:** native JSON preserves the semantic map. Import also accepts simple nested trees and compatible Mind Elixir documents.
- **Export:** Markdown and outline JSON projections in the core; standalone HTML with selectable node text and SVG connectors in the Qt editor. These exports are not full-fidelity round-trip formats.
- **Layout:** balanced, left, right and outline layouts, with collapsed branches retained in the document. Nodes with one to three icon entries place them to the left of the topic on the same row; four or more stay above it, including in visual exports.
- **Interactive editing:** inline node/link topics, drag-to-link creation, drag-and-drop moving, node properties, configurable shortcuts, zoom and pan.

## Build the core

Requires a C++17 toolchain and CMake 3.18 or newer. The CTest commands below require CMake/CTest 3.20 or newer. Qt is not required for the core.

Run from the repository root; these commands work in PowerShell and POSIX shells:

```sh
cmake -S . -B build/core -DCMAKE_BUILD_TYPE=Debug -DM3_BUILD_SHARED=ON -DM3_BUILD_TESTS=ON
cmake --build build/core --config Debug
ctest --test-dir build/core -C Debug --output-on-failure
cmake --install build/core --config Debug --prefix build/install
```

Use a separate build directory when changing generators or toolchains. `CMAKE_BUILD_TYPE` selects the configuration for single-config generators; `--config` and CTest's `-C` select it for multi-config generators such as Visual Studio.

| CMake option | Default | Purpose |
| --- | --- | --- |
| `M3_BUILD_SHARED` | `ON` | Build the core as a shared library; set `OFF` for static. |
| `M3_BUILD_TESTS` | `ON` at the top level | Build and register the CTest cases. |
| `M3_BUILD_QT` | `OFF` | Build the shared Qt editor library. |
| `M3_BUILD_QT_DEMO` | Value of `M3_BUILD_QT` | Build the demo; requires `M3_BUILD_QT=ON`. |

## Run the Qt demo

The editor supports Qt 5.15 or Qt 6.5 and newer, with Widgets and LinguistTools; building its tests also requires Qt Test. Select Qt 5 with `-DQT_DEFAULT_MAJOR_VERSION=5` (Qt 6 is the default). Make the matching Qt kit discoverable through `CMAKE_PREFIX_PATH`, `Qt5_DIR` or `Qt6_DIR`, and use a compatible compiler toolset.

For Windows with Visual Studio 2022 and an x64 MSVC Qt kit:

```powershell
cmake -S . -B build/qt -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=Debug -DM3_BUILD_SHARED=ON -DM3_BUILD_QT=ON -DM3_BUILD_QT_DEMO=ON -DM3_BUILD_TESTS=ON
cmake --build build/qt --config Debug
ctest --test-dir build/qt -C Debug --output-on-failure
cmake --install build/qt --config Debug --prefix build/install-qt
./build/install-qt/bin/m3_qt_demo.exe
```

Installation deploys Qt runtime dependencies on Windows. With no argument the demo opens its built-in sample map; pass one JSON file to open your own. The screenshot above shows a custom example map in the demo.

CTest runs Qt cases offscreen, except Qt 5 on Windows uses the native Windows platform. Emoji-grid navigation checks allow font- and DPI-dependent column counts. Do not set `QT_QPA_PLATFORM=offscreen` globally when launching the interactive demo.

## Embed the library

After installation, add the install prefix to your application's `CMAKE_PREFIX_PATH`. For an existing CMake application target named `my_app`, link the Qt-free core with:

```cmake
find_package(m3 CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE m3::core)
```

Include [`m3/m3.h`](include/m3/m3.h) for document operations or [`m3/m3_layout.h`](include/m3/m3_layout.h) for layout. The C API uses borrowed NUL-terminated UTF-8 inputs and owned output snapshots. Check `M3Status`, inspect `m3_last_error()` on failure, and release outputs with `m3_string_free()` or `m3_layout_result_free()`. Destroy model handles with `m3_mindmap_destroy()`; failed mutations leave the document unchanged.

To embed the Qt editor instead, request its package component:

```cmake
find_package(m3 CONFIG REQUIRED COMPONENTS qt_editor)
target_link_libraries(my_app PRIVATE m3::qt_editor)
```

[`m3::qt::MindMapEditor`](include/m3/qt/editor.h) is a `QWidget` that owns its model. Hosts provide a `QApplication`, use the GUI thread, and retain control of file handling and URL activation. Selection, layout direction, zoom and pan are view state, not persisted JSON. Core-only package discovery does not require Qt.

Subclasses may override `createNodeWidget(nodeId)` or `createLinkWidget(linkId)` to
return a new hidden parentless `QWidget` for the single visible selected node or
link; both defaults return null. The editor owns at most one themed interactive
bubble. Nodes anchor outside their bounds; links anchor beside the clicked stroke
or label, falling back to their label or curve midpoint for programmatic selection.
The bubble stays at normal UI pixel size during zoom, follows pan, and flips/clamps
to the viewport; oversized content remains accessible through scrolling. It never
changes graph geometry or camera placement. Creation is queued and never takes focus.
`nodeWidget()` / `linkWidget()` lend the current input of that kind; the matching
`nodeWidgetChanged(nodeId, widget)` / `linkWidgetChanged(linkId, widget)` signal
reports installation or retirement (null). Use `QPointer` across callbacks. Node and
link IDs may share a string without sharing a widget. Selection changes, successful
New/Open and the active kind's `refreshNodeWidget()` / `refreshLinkWidget()` retire
and recreate it; failed loads retain it. Refreshing the inactive kind does nothing.
Relayout, zoom, theme and size-hint changes keep the same input and scroll state.
An offscreen anchor hides its bubble; panning back shows it without taking focus.
Widget mouse/keyboard/wheel/drop input stays local, including editable children of
read-only maps. The viewport bubble is absent from JSON, history, clipboard and
HTML/painter exports; hosts explicitly refresh only when their own context data changes.
Ordinary link double-click editing and node gesture hooks remain unchanged.

The node-properties divider is a flat one-pixel line matching its control borders.
Properties styles use the Qt application palette's `Mid` role for borders/dividers
and `Midlight` for hover fills. Hosts with custom themes must update those application
roles; Qt stylesheet `palette(...)` values do not use per-widget palette overrides.

With canvas focus, `Ctrl+H/J/K/L` act like Left/Down/Up/Right: select the parent, next sibling, previous sibling, or first child. Arrow keys remain available. Navigation follows the logical tree in every layout, does not enter collapsed branches, and works in read-only maps. Text editing keeps its own key handling. Hosts can replace or clear the corresponding `EditorConfig::Shortcuts` lists.

`MindMapEditor::nodeClicked(nodeId)` reports a completed unmodified primary click on a node
body or topic, on release, including an already-selected node and plain selection of one node
from a group. It works in read-only maps. Programmatic/keyboard selection, modified clicks,
folding, dragging, decorations and other controls do not emit it. A hidden/disabled/replaced
or interrupted gesture is cancelled. The synchronous GUI-thread receiver may replace the
document or destroy the editor; navigation/file policy remains the host's responsibility.

Subclasses customize node gestures through protected `onNodeClicked(nodeId)`,
`onNodeDoubleClicked(nodeId)` and `onNodeActivated(nodeId)` hooks after native selection.
The public `nodeClicked` observation fires first; replacing/deleting the editor there cancels
the hook. Group-collapse clicks retain that observation but do not invoke a hook. Controls,
modified clicks, drags and selection/navigation APIs never invoke node hooks. Double-clicks
reach overrides even read-only; the default edits a writable topic. The first single release
is immediate, followed by one double hook unless that callback retires/replaces the view.
`activateNode` is a read-only-safe canvas command with an empty default shortcut list. A
navigation-only host can clear `shortcuts.addSibling`/`addSiblingBefore` and bind
`shortcuts.activateNode` to Return and Enter. Inline topics, property inputs and popups keep
their own Return handling. Ordinary maps retain Enter-to-add and F2-to-edit behavior.

`focusNode(nodeId)` accepts any inline draft, then reveals/selects and centers the requested
node in a shown, enabled editor at its current zoom and gives the canvas keyboard focus.
It works read-only, opens collapsed ancestors and does not emit `nodeClicked`. Unlike the
minimal scrolling of `revealNode()`, centering preserves the focused node through later host
resizes. Document replacement or editor destruction during reveal cancels the remaining focus;
`focusRoot()` retains its existing root-only behavior.

Right-click empty canvas and choose **Add Orphan Node** to start an independent tree. Add children normally, or use **Detach Subtree** on an attached node to make its whole branch independent. Drag an orphan root onto a node, or use **Move**, to reattach it. All trees support folding, properties, cross-links, undo/redo and save/reopen. Layout arranges the trees independently in a vertical stack; **Focus Main Node** still targets the main tree. Only that main root is protected from moving or deletion.

Automatic section numbering is enabled by default. Main and orphan roots remain unnumbered;
each tree starts its children at `1.`, with nested labels such as `1.1. Topic`. Hosts can disable
`EditorConfig::autoSectionNumbering` or choose `sectionNumberPattern` (`1.1`, `1.1.`, `1.1)`).
`setSectionNumbering(enabled, pattern)` changes both live. Numbers are display-only, including
in the HTML visual map: stored topics, inline edits and semantic exports remain unchanged.

`EditorConfig::showTreeEdges` defaults to `true`. Set it to `false` at construction for a
cross-link-only presentation: the canvas, `renderMap()` and HTML omit tree strokes, while
balanced placement, parent relationships, node borders, selection and keyboard hierarchy
remain intact. Cross-link identities and directions are unchanged; eligible single links can
be straight when the hierarchy strokes are hidden. This is editor-local presentation policy,
not a different layout or persisted document field.

Shift-click or Ctrl-click nodes to toggle them in a multi-selection. A plain click selects one node; Escape or an empty-space click clears the selection. With multiple nodes selected, **Delete** is the only mutating action: properties and editing handles are hidden, and right-clicking a selected member offers Delete and Copy. Deletion asks once, removes selected subtrees and their incident links, and counts overlapping ancestor/descendant selections once. Delete is disabled if the root is selected. Hosts can query `selectedNodeIds()`; `selectedNodeId()` is empty for a multi-selection, and `selectionChanged` still fires for every membership change.

The single-node context menu groups creation (including **Duplicate**) first, **Copy/Paste** second, then editing/appearance, folding, and structural operations. Clipboard actions retain their shortcuts and enablement rules; Paste is disabled in read-only maps.

**Copy** on the canvas copies the selected node subtrees, including hidden descendants and links between copied nodes. **Paste** appends them as children of the selected node with fresh node/link IDs, preserves their properties, and selects/reveals the first new root. Overlapping selections are copied once in document order. The entire paste is one undo/redo step; copying from read-only maps is allowed. Copy also supplies plain topic text for other applications, while text-field and link copying remain text-only. Other clipboard formats continue through the host's resource-insertion policy. URLs and image references remain literal and resolve against the destination editor: no files are acquired or copied by node Paste.

Right-click a single node and choose **Duplicate** to copy its entire branch, including folded descendants, immediately after it as a sibling. The copy preserves node properties and links whose endpoints are both inside the branch, including self-links; links to outside nodes are not duplicated. All copied nodes and links receive fresh IDs. Duplicating an orphan root places the copy after that tree; duplicating the main root creates the first independent tree without changing the main root. The new branch is selected and expanded, while the original's folds remain unchanged. Duplication is one undoable command, leaves the clipboard untouched, and is disabled in read-only maps.

The single-node context menu orders field editors as **Add Tags**, **Add Icons**, **Add URL**, **Add Image**, **Add Note**, matching the properties panel. **T** and **O** open the same tags input and searchable emoji picker directly below the selected node, without opening the panel. Both inputs retain existing entries and place the caret at the end for appending comma-separated values. Edits apply immediately and support undo/redo; Enter closes the tags input, while Escape dismisses either popup without reverting applied edits. **N** and Add Note use the host's note editor; URL and image entries use the host's insertion dialogs. All five actions are disabled in read-only maps and are absent for links, empty canvas and multi-selections.

In the properties panel or **Add Tags**, type part of a tag to see matches from other nodes in the map, including folded branches and orphan trees. Press Down in an empty entry to browse tags. Click a suggestion or use the arrow keys and Enter to complete just the entry at the caret. Escape dismisses the suggestions first. You can still type a new tag.

Select a single node to show its top-right create-link button (Lucide `waypoints`). Drag the button onto another node to create an undirected cross-link and immediately edit its topic. F2 or double-click edits an existing node/link topic inline; Enter accepts, Escape cancels the draft, and clicking outside saves. Canceling the first draft keeps the newly created link. A selected link shows a square at each endpoint; drag either square onto a visible node to change its source or destination. The drag previews the connection; release commits it. Escape, an interrupted drag, or an invalid/unchanged drop leaves the link intact.

Single cross-links use straight boundary-to-boundary segments when their selectable stroke
clears the nodes and there is room for their arrowheads. Blocked segments use the obstacle
router's detours. Self-links, parallel/reciprocal links and links beside a visible hierarchy
connector retain separate routes. The canvas, painter output and HTML share this routing.

Right-click a single node and choose **Expand All** or **Collapse All** to unfold or fold that node and every descendant. Other branches and orphan trees keep their current folds. Both actions work in read-only maps and are disabled on leaf nodes. Folding remains local view state: it does not change the saved map, undo/redo history or layout positions.

The expand/collapse circle sits outside the node on its children's side: left for left-going
branches, right for right-going branches. Balanced roots and Outline nodes keep one right-side circle.
It appears only while hovering the node, its child content, gap or circle; selection alone does not
show it. Crossing the gap keeps it visible, hovering the circle highlights it, and leaving hides it.
Leaf nodes have no circle.
The separate, selection-driven create-link button highlights on hover and returns to neutral on leave.
Both controls use the current palette. Painter exports omit the interactive expansion control;
HTML exports retain an inert external fold indicator.

Default node outlines, tree connectors and cross-links blend the palette's text color into the
canvas background, starting at 65% foreground. The foreground share increases as needed to retain
at least 3:1 contrast against the opaque canvas; if the theme's original foreground is already
below that threshold, it is kept without further dimming. Explicit branch colors still override
node outlines and tree connectors; selection highlights remain unchanged. HTML exports use the same strokes.

`MindMapEditor::automaticBranchColors()` returns the automatic branch palette (hex strings,
excluding manual-only colors) without constructing a widget. Hosts generating complete native
JSON snapshots can assign these to root children's `style.branchColor`; descendants inherit.
`loadJson()` still preserves supplied colors and never recolors imported documents. The normal
`autoRandomBranchColor` setting applies only to newly created branches, not loaded snapshots.

Tag outlines use a fixed 40% of the palette's text color over the tag's base background,
including the text color's alpha, without the node-stroke contrast adjustment. Tag text
and fill remain theme-derived even on custom-colored nodes. Native and exported maps match.

A node with a URL shows a chain-link indicator (Lucide `link`) beside its topic. Clicking it emits `nodeLinkActivated`; the host decides how to open the URL. Nodes with a nonempty note show a Lucide `sticky-note` indicator immediately left of the URL indicator, or at the right of their content when no URL is set. The expansion button, create-link button, note indicator and URL indicator share a 20×20 logical-pixel box at 100% zoom and scale together with the node.

Right-click a node's URL indicator for **Open Link**, followed by **Copy Link**. Open Link emits `nodeLinkActivated(nodeId, url, fromContextMenu)` with the clicked node, the same resolved URL as clicking the indicator, and `fromContextMenu = true` (false for indicator clicks). Hosts use the origin to choose opening behavior while retaining their security policy. Copy Link copies the stored URL verbatim, including relative paths, without opening it. Both work in read-only maps and do not depend on which node is selected. Node bodies, empty canvas, cross-links and multi-selections retain their usual context menus.

The link context menu contains **Rename/Edit**, a separator, the exclusive direction choices `---`, `<---`, `--->`, `<--->`, another separator, and **Delete**. Arrows refer to stored source/target order, not left/right screen positions. **Link properties** remains in the toolbar. Direction choices preserve endpoint order and unrelated metadata. Native JSON retains reverse/both arrows in `style.arrowDirection` (`"backward"`/`"both"`) with `directed: true`; without either recognized value, `directed` retains its usual forward/undirected rendering. The Qt view, HTML articles and Markdown cross-references honor this style; other styles remain presentation-only in Markdown. Endpoint squares are selection UI only and are never saved or exported.

### Content image references

`m3_mindmap_collect_image_references(json, &images)` parses the same input formats as
`m3_mindmap_from_json()` and returns an owned JSON array of image URL strings. It visits
all nodes in main-tree then orphan-tree preorder, including folded descendants, retaining
duplicates and empty URLs. It does not fetch, resolve, filter or rewrite references and
never mutates the input. Release the snapshot with `m3_string_free()`; a supplied output
slot is null on failure. Hosts own path admission, URL decoding and resource copying.

### Markdown export

`m3_mindmap_to_markdown()` and `MindMapEditor::toMarkdown()` produce a readable document,
not a dump or backup of the map. The main topic is H1; levels 2–6 use H2–H6 and levels 7
onward become nested list items. Orphan trees start again at H1, and folded descendants
remain included.

Nonempty icons and tags appear in compact, unlabeled rows; tags use `#tag` notation.
URLs are clickable, notes are
plain-text paragraphs with preserved line breaks, and images use their topic as alt text.
Notes remain literal text: Markdown/HTML characters are escaped, not interpreted. Notes
and images below level 6 stay inside their list item. Cross-references sit below each
originating topic, before its notes, and link directly to the destination heading or list
item. As in HTML, labels are tooltips and optional icons precede the destination topic.
Forward/backward links follow their arrow; undirected/both links appear at both endpoints,
with one entry per self-link. There is no separate relationship appendix. Image dimensions,
visual styles, duplicate image-URL rows and empty metadata are omitted. Invisible node anchors
keep relationship links unambiguous even when topics repeat. Resource copying belongs to
the host; the core does not fetch images or resolve URLs.

### HTML export

`MindMapEditor::toHtml()` exports real HTML nodes and inline SVG branches/cross-links, not an
image of the whole map. The complete visible map is laid out directly at its natural 100% size.
There is no nested scroll area, width cap, fitting script, or viewer toolbar; large maps extend
the normal document. Resizing the browser does not shrink the map. Text remains selectable and
searchable, and visual topics link to their articles below the map.

Articles include every tree and folded descendant. Levels 1–6 use H1–H6 without list wrappers;
deeper nodes use nested list items with a single marker gutter. Each main or orphan root starts
at H1 with its own topic, never an extra orphan-tree title. Every node has separate rows for its
title, icons, tag badges, URL with a link icon, and links to other nodes, omitting absent rows.
Notes and supplied images follow. Relationship labels remain link tooltips; notes stay escaped
plain text rather than being interpreted as Markdown or HTML.

Styles and supplied image pixels are embedded for offline content. The tab favicon uses the
[m3 logo hosted on GitHub](https://raw.githubusercontent.com/vnotex/m3/main/pics/m3.png), so the
favicon itself needs network access. Pending or failed host image requests have explicit
placeholders. Articles reuse cached pixels even for folded nodes; export never fetches node-image
URLs or starts hidden-node requests. Hosts needing all images must expand and settle requests
first. Fonts are referenced by their resolved families, not redistributed, so another machine
may substitute its available fonts.

This is a projection of committed content, not another editable mind-map UI. Editor selection,
zoom, pan, hover and uncommitted drafts do not change the output or the source document. The HTML
requires no JavaScript. Print hosts can fit the map separately while retaining readable articles.

For shared-library builds, make the m3 runtime libraries available to your application; the Qt editor also needs its matching Qt runtime and plugins. See the installed-package [core consumer](tests/consumer/CMakeLists.txt) and [Qt consumer](tests/qt_consumer/CMakeLists.txt) examples for linking and Windows DLL copying.

## Development

- [`include/m3/`](include/m3/) contains the public API; [`src/`](src/) implements the core and optional Qt layer.
- [`examples/`](examples/) contains the Qt demo and its open/save/export actions.
- [`tests/`](tests/) covers model, layout, ownership, allocation failures and Qt behavior. The [CI workflow](.github/workflows/ci.yml) also validates installed packages on Windows/Linux for the core and Windows for Qt.
- [`AGENTS.md`](AGENTS.md) documents architecture, coding patterns and focused test commands.

## License

Licensed under the [GNU Lesser General Public License v3.0](LICENSE). Bundled third-party components retain their own license notices in [`third_party/`](third_party/).
