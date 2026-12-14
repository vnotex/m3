#ifndef M3_MARKDOWN_CODEC_H
#define M3_MARKDOWN_CODEC_H
#include "model.h"
namespace m3 {
struct MarkdownOptions {
    bool include_anchors = true;
    bool escape_text = true;
};
std::string encode_markdown(const Model &model, const MarkdownOptions &options = {});
}
#endif
