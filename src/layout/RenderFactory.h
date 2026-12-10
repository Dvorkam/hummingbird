#pragma once

#include <memory>

namespace Hummingbird::DOM {
class Element;
class Node;
class Text;
}  // namespace Hummingbird::DOM

namespace Hummingbird::Layout {

class RenderObject;

class RenderFactory {
public:
    static std::unique_ptr<RenderObject> create_block_box(const DOM::Node* dom_node);
    static std::unique_ptr<RenderObject> create_shrink_to_fit_block_box(const DOM::Node* dom_node);
    static std::unique_ptr<RenderObject> create_flex_box(const DOM::Node* dom_node);
    static std::unique_ptr<RenderObject> create_inline_flex_box(const DOM::Node* dom_node);
    static std::unique_ptr<RenderObject> create_grid_box(const DOM::Node* dom_node);
    static std::unique_ptr<RenderObject> create_inline_box(const DOM::Node* dom_node);
    static std::unique_ptr<RenderObject> create_inline_block_box(const DOM::Node* dom_node);
    static std::unique_ptr<RenderObject> create_list_item(const DOM::Node* dom_node);
    static std::unique_ptr<RenderObject> create_break(const DOM::Node* dom_node);
    static std::unique_ptr<RenderObject> create_rule(const DOM::Node* dom_node);
    static std::unique_ptr<RenderObject> create_select(const DOM::Element* dom_node);
    static std::unique_ptr<RenderObject> create_text_box(const DOM::Text* dom_node);
    static std::unique_ptr<RenderObject> create_image(const DOM::Element* dom_node);
    static std::unique_ptr<RenderObject> create_svg(const DOM::Element* dom_node);
    static std::unique_ptr<RenderObject> create_table(const DOM::Node* dom_node);
    static std::unique_ptr<RenderObject> create_table_section(const DOM::Node* dom_node);
    static std::unique_ptr<RenderObject> create_table_row(const DOM::Node* dom_node);
    static std::unique_ptr<RenderObject> create_table_cell(const DOM::Node* dom_node);
};

}  // namespace Hummingbird::Layout
