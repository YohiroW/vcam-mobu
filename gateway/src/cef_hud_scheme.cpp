#include "cef_scheme.hpp"
#include "include/cef_parser.h"
#include "include/wrapper/cef_stream_resource_handler.h"
#include <map>

namespace vcam {
namespace fs = std::filesystem;
namespace {

class HudSchemeFactory final : public CefSchemeHandlerFactory {
public:
  explicit HudSchemeFactory(fs::path root) : root_(std::move(root)) {}

  CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString&,
                                       CefRefPtr<CefRequest> request) override {
    CefURLParts parts;
    if (!CefParseURL(request->GetURL(), parts) || CefString(&parts.host) != "hud") {
      return nullptr;
    }
    auto path =
        CefURIDecode(CefString(&parts.path), true,
                     static_cast<cef_uri_unescape_rule_t>(UU_NORMAL | UU_SPACES | UU_PATH_SEPARATORS |
                                                          UU_URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS))
            .ToWString();
    if (path == L"/" || path.empty()) {
      path = L"/index.html";
    }
    if (path.front() != L'/' || path.find_first_of(L"\\:") != path.npos || path.find(L'\0') != path.npos) {
      return nullptr;
    }
    fs::path relative(path.substr(1));
    if (relative.empty() || relative.has_root_path()) {
      return nullptr;
    }
    for (const auto& component : relative) {
      if (component == L"..") {
        return nullptr;
      }
    }
    std::error_code ec;
    const auto file = fs::canonical(root_ / relative, ec);
    if (ec || !fs::is_regular_file(file, ec)) {
      return nullptr;
    }
    const auto contained = file.lexically_relative(root_);
    if (contained.empty() || *contained.begin() == L"..") {
      return nullptr;
    }
    static const std::map<fs::path, std::string> types{
        {".html", "text/html"},        {".js", "text/javascript"},   {".mjs", "text/javascript"},
        {".css", "text/css"},          {".svg", "image/svg+xml"},    {".png", "image/png"},
        {".json", "application/json"}, {".wasm", "application/wasm"}};
    auto mime = types.find(file.extension());
    auto stream = CefStreamReader::CreateForFile(file.wstring());
    if (!stream) {
      return nullptr;
    }
    CefResponse::HeaderMap headers{{"Access-Control-Allow-Origin", "*"}};
    return new CefStreamResourceHandler(200, "OK",
                                        mime == types.end() ? "application/octet-stream" : mime->second,
                                        std::move(headers), stream);
  }

private:
  fs::path root_;
  IMPLEMENT_REFCOUNTING(HudSchemeFactory);
};
} // namespace

CefRefPtr<CefSchemeHandlerFactory> createHudSchemeFactory(const fs::path& root) {
  return new HudSchemeFactory(root);
}
} // namespace vcam
