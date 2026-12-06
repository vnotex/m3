#include <m3/m3.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#define CALL(expression) do { M3Status status = (expression); if (status != M3_OK) { \
    fprintf(stderr,"%s: status %d: %s\n",#expression,(int)status,m3_last_error()); goto cleanup; } } while (0)
#define CHECK(expression) do { if (!(expression)) { fprintf(stderr,"Failed: %s\n",#expression); goto cleanup; } } while (0)
static int near(double actual, double expected) { return fabs(actual-expected) < 1e-9; }
int main(void) {
    int result = 1;
    M3Mindmap *map = NULL, *copy = NULL;
    char *document = NULL, *layout = NULL, *link = NULL, *markdown = NULL, *images = NULL, *link_refs = NULL;
    char *invalid = (char *)1;
    M3LayoutResult *tree = NULL;
    const M3LayoutOptions options = {M3_LAYOUT_RIGHT,40,20};
    const M3NodeSize sizes[] = {{"r",100,40},{"a",60,20}};
    const M3LayoutNode nodes[] = {{M3_NO_PARENT,100,40},{0,60,20}};
    CALL(m3_mindmap_create("r","Root",&map));
    CALL(m3_mindmap_insert_node(map,"r",M3_APPEND,"{\"id\":\"a\",\"topic\":\"Child 世界 🌍\",\"hyperLink\":\"target.md#sec\",\"image\":{\"url\":\"images/世界.png\",\"width\":0,\"height\":0}}"));
    CALL(m3_mindmap_add_link(map,"{\"id\":\"related\",\"source\":\"r\",\"target\":\"a\",\"directed\":true,\"topic\":\"Related\",\"icon\":\"reference\",\"style\":{\"color\":\"#336699\"}}"));
    CALL(m3_mindmap_update_link(map,"related","{\"topic\":\"Updated\",\"icon\":\"arrow\",\"style\":{\"width\":2},\"directed\":false}"));
    CALL(m3_mindmap_to_markdown(map,&markdown));
    CALL(m3_mindmap_to_json(map,&document));
    puts(document);
    CALL(m3_mindmap_from_json(document,&copy));
    CHECK(m3_mindmap_collect_image_references(NULL,&invalid) == M3_ERR_INVALID_ARGUMENT);
    CHECK(invalid == NULL && *m3_last_error());
    CHECK(m3_mindmap_collect_image_references(document,NULL) == M3_ERR_INVALID_ARGUMENT);
    CHECK(*m3_last_error());
    CALL(m3_mindmap_collect_image_references(document,&images));
    CHECK(!*m3_last_error());
    CHECK(m3_mindmap_collect_link_references(NULL,&invalid) == M3_ERR_INVALID_ARGUMENT);
    CHECK(invalid == NULL && *m3_last_error());
    CHECK(m3_mindmap_collect_link_references(document,NULL) == M3_ERR_INVALID_ARGUMENT);
    CHECK(*m3_last_error());
    CALL(m3_mindmap_collect_link_references(document,&link_refs));
    CHECK(!*m3_last_error());
    CHECK(strstr(link_refs,"\"nodeId\":\"a\"") != NULL && strstr(link_refs,"\"url\":\"target.md#sec\"") != NULL);
    CHECK(strstr(link_refs,"\"nodeId\":\"r\"") == NULL);
    m3_string_free(link_refs); link_refs = NULL;
    CALL(m3_mindmap_collect_link_references("{\"schemaVersion\":1,\"rootId\":\"r\",\"orphanIds\":[\"o\"],\"nodes\":[{\"id\":\"r\",\"topic\":\"Root\",\"children\":[\"a\"]},{\"id\":\"a\",\"topic\":\"A\",\"hyperLink\":\"dup.md\"},{\"id\":\"o\",\"topic\":\"Orphan\",\"hyperLink\":\"dup.md\"}],\"crossLinks\":[]}",&link_refs));
    CHECK(strstr(link_refs,"\"nodeId\":\"a\"") != NULL && strstr(link_refs,"\"nodeId\":\"o\"") != NULL);
    m3_string_free(link_refs); link_refs = NULL;
    CALL(m3_mindmap_collect_link_references("{\"nodeData\":{\"id\":\"me-root\",\"topic\":\"ME\",\"hyperLink\":\"me.md\",\"children\":[]}}",&link_refs));
    CHECK(strstr(link_refs,"\"nodeId\":\"me-root\"") != NULL && strstr(link_refs,"\"url\":\"me.md\"") != NULL);
    m3_string_free(link_refs); link_refs = NULL;
    CHECK(m3_mindmap_collect_link_references("{bad",&link_refs) == M3_ERR_JSON && link_refs == NULL);
    m3_string_free(document); document = NULL;
    m3_mindmap_destroy(map); map = NULL;
    CHECK(strcmp(images,"[\"images/世界.png\"]") == 0);
    CHECK(strstr(markdown,"# <a id=\"m3-node-72\"></a>Root\n") != NULL);
    CHECK(strstr(markdown,"## <a id=\"m3-node-61\"></a>Child 世界 🌍\n") != NULL);
    puts(markdown);
    CALL(m3_mindmap_get_link_json(copy,"related",&link));
    CHECK(strstr(link,"Updated") != NULL && strstr(link,"arrow") != NULL);
    CALL(m3_mindmap_layout_json(copy,sizes,2,&options,&layout));
    puts(layout);
    CALL(m3_layout_tree(nodes,2,&options,&tree));
    CHECK(tree->node_count == 2);
    CHECK(near(tree->rects[0].x,-50) && near(tree->rects[0].y,-20));
    CHECK(near(tree->rects[1].x,90) && near(tree->rects[1].y,-10));
    CHECK(near(tree->bounds.x,-50) && near(tree->bounds.y,-20));
    CHECK(near(tree->bounds.width,200) && near(tree->bounds.height,40));
    puts("m3 C99 application passed");
    result = 0;
cleanup:
    m3_layout_result_free(tree);
    m3_string_free(link);
    m3_string_free(layout);
    m3_string_free(document);
    m3_string_free(markdown);
    m3_string_free(images);
    m3_string_free(link_refs);
    m3_mindmap_destroy(copy);
    m3_mindmap_destroy(map);
    return result;
}
