#include "vcam/hud_renderer.hpp"
namespace vcam {
std::unique_ptr<IHudRenderer> createCefHudRenderer() { return {}; }
void shutdownHudRuntime() {}
} // namespace vcam
