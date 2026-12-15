#ifndef M3_H
#define M3_H
#include "m3_layout.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct M3Mindmap M3Mindmap;
#define M3_APPEND ((size_t)-1)
/* All text is NUL-terminated UTF-8. Inputs are borrowed for the call.
 * Output strings are owned snapshots, freed with m3_string_free; they survive
 * edits and model destruction. Output slots must not own live allocations;
 * valid output slots are initialized to NULL even on failure.
 * Independent handles may be used concurrently; synchronize a shared handle.
 * No exception crosses this API. Failed mutations leave the document unchanged.
 * Native JSON is schemaVersion 1, a flat ordered forest plus crossLinks.
 * Unknown native document/record keys and duplicate JSON members are rejected.
 * Styles are opaque objects.
 * Node/link IDs are immutable, case-sensitive, separate namespaces.
 *
 * JSON document schema (text is opaque; no URL fetching or Markdown processing):
 *   {"schemaVersion":1,"rootId":"r","nodes":[{"id":"r"}],"crossLinks":[]}
 * schemaVersion/rootId/nodes are required; crossLinks defaults to []. Optional
 * orphanIds is an ordered array of unique existing node IDs, excluding rootId;
 * it defaults to [] and is omitted from output when empty. The main root and
 * orphan roots are parentless. Every other node has exactly one parent and is
 * reachable from one of those roots by ordered children IDs. Empty documents,
 * duplicate IDs/children, unlisted disconnected components and cycles fail.
 * Node fields: required nonempty id; topic/hyperLink/note default to "";
 * style to {}; tags/icons/children to []; image to null.
 * Expansion is editor-local view state, not node data. Legacy expanded fields
 * in complete node records (imports and leaf insertion) must be boolean and
 * are discarded; JSON output never includes expanded.
 * tags/icons retain string order and duplicates. image is null or an object
 * with required url string and finite nonnegative width/height numbers. Zero
 * image dimensions mean unspecified metadata, not measured layout dimensions.
 * Link fields: required nonempty id/source/target and boolean directed;
 * topic/icon default to "", style to {}. Endpoints must exist. Self-links,
 * parallel links with distinct IDs and cross-link cycles are permitted.
 * Endpoint order is preserved even for undirected links.
 * Styles permit arbitrary nested JSON; other native records reject unknown keys.
 * Decoded NUL characters in keys/values and invalid UTF-8 are not representable.
 * JSON export includes all semantic fields, nodes in preorder of the main tree
 * then each orphan tree in orphanIds order, and links in ID byte order.
 * Whitespace, object-key order and numeric spelling are not stable.
 * Geometry never changes the persisted semantic document.
 *
 * Malformed JSON/duplicate members return JSON; schema/type/hierarchy failures
 * return SCHEMA. Invalid direct strings/pointers/indexes/options return
 * INVALID_ARGUMENT; missing IDs/endpoints return NOT_FOUND; duplicate IDs on
 * insertion return ALREADY_EXISTS. Main-root removal/movement and moves into one's
 * own subtree return INVALID_OPERATION. See m3_last_error for diagnostics. */
M3_API M3Status m3_mindmap_create(const char *root_id, const char *topic, M3Mindmap **out_map);
/* Import also accepts a simple nested node tree, e.g.
 *   {"topic":"Root","children":[{"topic":"Child"},{}]}
 * Every node field is optional: omitted id is generated, topic defaults to "",
 * children to [], and other attributes use native defaults. An empty object is
 * a blank root. Supplied IDs must be nonempty strings and unique; generated
 * m3-auto-N IDs (N starts at 1) follow preorder, skipping all supplied IDs.
 * Simple trees accept native attributes; image url/width/height may also be
 * omitted (""/0/0). Unknown node fields are ignored; supplied known fields must
 * have valid types. Children are nested objects, not IDs. Native document
 * markers schemaVersion/rootId/orphanIds/nodes/crossLinks and envelope markers
 * nodeData/linkData are reserved at the top level; invalid marked documents
 * never fall back to simple-tree decoding.
 *
 * A compatible Mind Elixir v1.1.3 envelope is detected by nodeData (no producer
 * version marker is available). Mixing nodeData
 * with schemaVersion/rootId/orphanIds/nodes/crossLinks is rejected; invalid foreign input
 * never falls back to native decoding. Nested node fields are optional as above;
 * all ordered children and supplied IDs are preserved. topic/hyperLink/style/
 * tags/icons map to native fields; expanded is validated and discarded as above.
 * The memo extension maps to note. Optional ID-keyed linkData requires matching
 * record IDs and existing from/to endpoints; label maps to topic, directed is
 * true, and icon/style use native defaults. Unmapped foreign fields are ignored,
 * including direction/root/parent, note/image, link delta1/delta2 and extensions;
 * no source metadata or layout is retained. Parser restrictions still apply to
 * ignored fields. JSON export always uses native schemaVersion 1. Node insertion,
 * node patches and link mutations continue accepting only native records. */
M3_API M3Status m3_mindmap_from_json(const char *json_utf8, M3Mindmap **out_map);
/* Collect image URLs from any JSON document accepted by m3_mindmap_from_json.
 * Returns an owned JSON array of strings in main-tree-then-orphan-tree preorder,
 * including all descendants regardless of editor visibility. Each present image
 * contributes one URL, including duplicates and empty strings. URLs are not
 * fetched, filtered, normalized or decoded beyond JSON string decoding.
 * Input is borrowed and unchanged; the snapshot survives input release and must
 * be freed with m3_string_free. Both arguments are required; a supplied output
 * slot is set to NULL before work, including on failure. Empty/malformed JSON
 * and invalid schemas retain the importer's status and diagnostic conventions. */
M3_API M3Status m3_mindmap_collect_image_references(const char *json_utf8, char **out_json);
/* Collect node hyperlink URLs from any JSON document accepted by m3_mindmap_from_json.
 * Returns an owned JSON array of {"nodeId":string,"topic":string,"url":string} objects
 * in main-tree-then-orphan-tree preorder, including all descendants regardless of editor
 * visibility. Every node with a nonempty hyperLink contributes one entry, including
 * duplicate URLs across distinct nodes. URLs are not fetched, filtered, normalized or
 * decoded beyond JSON string decoding.
 * Input is borrowed and unchanged; the snapshot survives input release and must
 * be freed with m3_string_free. Both arguments are required; a supplied output
 * slot is set to NULL before work, including on failure. Empty/malformed JSON
 * and invalid schemas retain the importer's status and diagnostic conventions. */
M3_API M3Status m3_mindmap_collect_link_references(const char *json_utf8, char **out_json);
M3_API M3Status m3_mindmap_to_json(const M3Mindmap *map, char **out_json);
/* Lossy nested outline, not native schemaVersion 1 or a full-document export.
 * Each node is {"id":string,"topic":string,"children":[node,...]}.
 * The main root object additionally has an optional "orphans":[node,...] array
 * in orphanIds order, omitted when empty. All tree roots are level 1; every
 * descendant is included without a depth limit. Leaves have children: [].
 * Construction and serialization are iterative.
 * Preserves literal topics (including empty strings) and stored child order,
 * including all descendants. Omits all other attributes,
 * cross-links and geometry; editor visibility does not affect the outline.
 * The document is unchanged. Both arguments are required; a non-null output
 * slot is set to NULL even on failure. The independent UTF-8 snapshot survives
 * edits/destruction and must be released with m3_string_free. */
M3_API M3Status m3_mindmap_get_outline_json(const M3Mindmap *map, char **out_json);
/* Markdown text projection, not a round-trip format. Visits every node in stored
 * main-tree-then-orphan-tree preorder, with each tree starting at depth 0.
 * Includes all descendants: depths 0-5 use headings H1-H6,
 * deeper nodes use nested lists. Stable ID-derived HTML anchors identify nodes.
 * A readable document: unlabeled nonempty icons/tags, clickable URLs, notes as
 * paragraphs, and images with topic alt text. Tags use #tag notation. Cross-links
 * appear beneath each originating topic, linking to destination topics with
 * optional icons and authored labels as tooltips, never internal link IDs.
 * Like HTML articles, backward arrows reverse navigation; undirected/both arrows
 * link both ways (once per self-link). The recognized style.arrowDirection values
 * are "backward" and "both". Other styles, layout, image dimensions and empty
 * metadata are omitted. Empty topics display (untitled).
 * Stored Markdown/HTML is escaped as literal text. Notes preserve blank-line
 * paragraphs and single line breaks (backslash + LF); inline line breaks use <br>.
 * URL destinations are escaped, not resolved, fetched or scheme-validated.
 * UTF-8 without BOM, structural LF newlines and exactly one final LF; even a
 * blank map produces text. The independent NUL-terminated snapshot survives
 * edits/destruction and must be released with m3_string_free. Both arguments
 * are required; a non-null output slot is set to NULL even on failure. */
M3_API M3Status m3_mindmap_to_markdown(const M3Mindmap *map, char **out_markdown);
typedef struct M3MarkdownOptions {
    /* Non-zero emits <a id="m3-node-..."></a> HTML anchors on headings/items
     * and links cross-references to those anchors. When 0, anchors are omitted
     * and cross-references emit readable text labels instead of anchor links. */
    int include_anchors;
    /* Non-zero projects stored text literally, independently of include_anchors.
     * M3_USE_CMARK builds escape for the VNote parser and field context, keeping
     * harmless punctuation such as #tag readable. Standalone builds default to
     * conservative punctuation escaping. Zero allows authored Markdown/HTML in
     * topics, tags, icons and notes while protecting link brackets and destinations. */
    int escape_text;
} M3MarkdownOptions;
/* Parameterized Markdown projection. Passing NULL options is identical to
 * m3_mindmap_to_markdown (include_anchors=1, escape_text=1). */
M3_API M3Status m3_mindmap_to_markdown_with_options(
    const M3Mindmap *map, const M3MarkdownOptions *options, char **out_markdown);
M3_API void m3_mindmap_destroy(M3Mindmap *map);
M3_API M3Status m3_mindmap_get_node_json(const M3Mindmap *map, const char *node_id, char **out_json);
/* Insert one leaf at [0, sibling_count] or M3_APPEND. A non-null empty parent_id
 * inserts an orphan root; otherwise it names the parent node. NULL is invalid.
 * A legacy boolean expanded field is accepted and discarded, as with imports. */
M3_API M3Status m3_mindmap_insert_node(M3Mindmap *map, const char *parent_id, size_t index, const char *node_json);
/* Top-level replacement patch; id/children/expanded forbidden (SCHEMA).
 * Only image accepts null. Rejected patches leave every field unchanged. */
M3_API M3Status m3_mindmap_update_node(M3Mindmap *map, const char *node_id, const char *patch_json);
/* A non-null empty new_parent_id detaches/reorders in the orphan-root list;
 * otherwise it attaches to the named node. NULL is invalid. For same-parent
 * reorder (including orphans), index is interpreted AFTER removal. Main-root
 * moves and moves into one's own subtree are invalid operations. */
M3_API M3Status m3_mindmap_move_node(M3Mindmap *map, const char *node_id, const char *new_parent_id, size_t index);
/* Removes descendants and incident links. Only the main root is protected. */
M3_API M3Status m3_mindmap_remove_subtree(M3Mindmap *map, const char *node_id);
M3_API M3Status m3_mindmap_get_link_json(const M3Mindmap *map, const char *link_id, char **out_json);
M3_API M3Status m3_mindmap_add_link(M3Mindmap *map, const char *link_json);
/* Replaces supplied source/target/directed/topic/icon/style; id forbidden. */
M3_API M3Status m3_mindmap_update_link(M3Mindmap *map, const char *link_id, const char *patch_json);
M3_API M3Status m3_mindmap_remove_link(M3Mindmap *map, const char *link_id);
typedef struct M3NodeSize { const char *id; double width, height; } M3NodeSize;
/* One valid measurement per model node is required. Duplicates are invalid and
 * unknown IDs return NOT_FOUND. Returns the complete forest and all cross-links as
 * nodes/treeEdges/crossLinks/bounds, not routed paths; editor folding has no effect. */
M3_API M3Status m3_mindmap_layout_json(const M3Mindmap *map, const M3NodeSize *sizes,
    size_t size_count, const M3LayoutOptions *options, char **out_layout_json);
#ifdef __cplusplus
}
#endif
#endif
