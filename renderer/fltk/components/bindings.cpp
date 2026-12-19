#include "bindings.hpp"

#include <set>

namespace openui_fltk {

int bindSignatureProps(openui::Library& library, const openui::json& spec) {
  int marked = 0;
  if (!spec.is_object() || !spec.contains("components") || !spec["components"].is_object()) return 0;
  for (const auto& [name, component] : spec["components"].items()) {
    if (!component.is_object() || !component.contains("signature") || !component["signature"].is_string()) continue;
    const std::string signature = component["signature"].get<std::string>();
    const auto it = library.components.find(name);
    if (it == library.components.end()) continue;
    for (const auto& p : it->second.props) {
      // A parameter starts after '(' or ", " and reads "name: $binding<" or "name?: $binding<".
      for (const char* colon : {": $binding<", "?: $binding<"}) {
        const std::string needle = p.name + colon;
        const size_t at = signature.find(needle);
        if (at == std::string::npos || at == 0 || (signature[at - 1] != '(' && signature[at - 1] != ' ')) continue;
        library.setBindable(name, p.name);
        ++marked;
        break;
      }
    }
  }
  return marked;
}

}  // namespace openui_fltk
