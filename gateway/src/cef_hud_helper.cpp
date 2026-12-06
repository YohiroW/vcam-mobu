#include "cef_scheme.hpp"
#include "include/cef_app.h"

namespace {
class NativePostMessage final : public CefV8Handler {
public:
  bool Execute(const CefString&, CefRefPtr<CefV8Value>, const CefV8ValueList& args, CefRefPtr<CefV8Value>&,
               CefString& exception) override {
    if (args.size() != 1 || !args[0]->IsString()) {
      exception = "postMessage requires one JSON string";
      return true;
    }
    auto msg = CefProcessMessage::Create("vcam_hud_msg");
    msg->GetArgumentList()->SetString(0, args[0]->GetStringValue());
    CefV8Context::GetCurrentContext()->GetFrame()->SendProcessMessage(PID_BROWSER, msg);
    return true;
  }

private:
  IMPLEMENT_REFCOUNTING(NativePostMessage);
};

class HudHelper final : public CefApp, public CefRenderProcessHandler {
public:
  void OnRegisterCustomSchemes(CefRawPtr<CefSchemeRegistrar> registrar) override {
    vcam::registerHudScheme(registrar);
  }
  CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override { return this; }
  void OnContextCreated(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                        CefRefPtr<CefV8Context> context) override {
    if (!frame->IsMain()) {
      return;
    }
    auto native = CefV8Value::CreateObject(nullptr, nullptr);
    native->SetValue("postMessage", CefV8Value::CreateFunction("postMessage", new NativePostMessage),
                     V8_PROPERTY_ATTRIBUTE_READONLY);
    context->GetGlobal()->SetValue("__VCAM_NATIVE__", native, V8_PROPERTY_ATTRIBUTE_READONLY);
  }

private:
  IMPLEMENT_REFCOUNTING(HudHelper);
};
} // namespace

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE, wchar_t*, int) {
  return CefExecuteProcess(CefMainArgs(instance), new HudHelper, nullptr);
}
