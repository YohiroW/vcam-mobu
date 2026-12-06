#pragma once
#include "include/cef_scheme.h"
#include <filesystem>

namespace vcam {
inline void registerHudScheme(CefRawPtr<CefSchemeRegistrar> registrar) {
  registrar->AddCustomScheme("vcam", CEF_SCHEME_OPTION_STANDARD | CEF_SCHEME_OPTION_LOCAL |
                                         CEF_SCHEME_OPTION_SECURE | CEF_SCHEME_OPTION_CORS_ENABLED |
                                         CEF_SCHEME_OPTION_FETCH_ENABLED);
}

CefRefPtr<CefSchemeHandlerFactory> createHudSchemeFactory(const std::filesystem::path& root);
} // namespace vcam
