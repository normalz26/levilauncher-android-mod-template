#include "mod/MyMod.h"

#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <android/keycodes.h>
#include <dlfcn.h>
#include <jni.h>

#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_impl_android.h"
#include "imgui_impl_opengl3.h"

namespace {

constexpr const char* kModuleId = "admin.ultimate.panel";
constexpr const char* kButtonId = "admin.ultimate.btn";

std::atomic<bool> g_modEnabled{true};
std::atomic<bool> g_showMenu{false};
std::atomic<bool> g_useFloatingBtn{true};
std::atomic<bool> g_useKeyboardKey{true};
bool g_imguiInitialized = false;

std::atomic<bool> g_eduMode{false};
std::atomic<bool> g_previewMode{false};
std::atomic<bool> g_adminTunnelView{false};

char g_cmdBuffer[256] = "/gamemode spectator @s";
std::vector<std::string> g_cmdHistory;

void* g_addrSwapBuffers = nullptr;
void* g_addrKeyEvent = nullptr;
void* g_addrEduMode = nullptr;
void* g_addrPreview = nullptr;

EGLBoolean (*orig_eglSwapBuffers)(EGLDisplay dpy, EGLSurface surface) = nullptr;
jboolean (*orig_KeyEvent_fromJava)(JNIEnv*, jobject, jobject, jint, jint, jint, jint, jlong, jlong) = nullptr;
jboolean (*orig_isEduMode)(JNIEnv* env, jobject thiz) = nullptr;
jboolean (*orig_isPreview)(JNIEnv* env, jobject thiz) = nullptr;

void ExecuteMinecraftCommand(const std::string& cmd) {
    if (cmd.empty()) return;
    g_cmdHistory.insert(g_cmdHistory.begin(), cmd);
    if (g_cmdHistory.size() > 5) {
        g_cmdHistory.pop_back();
    }
}

jboolean hook_isEduMode(JNIEnv* env, jobject thiz) {
    if (g_modEnabled.load() && g_eduMode.load()) return JNI_TRUE;
    return orig_isEduMode ? orig_isEduMode(env, thiz) : JNI_FALSE;
}

jboolean hook_isPreview(JNIEnv* env, jobject thiz) {
    if (g_modEnabled.load() && g_previewMode.load()) return JNI_TRUE;
    return orig_isPreview ? orig_isPreview(env, thiz) : JNI_FALSE;
}

jboolean hook_KeyEvent_fromJava(
    JNIEnv* env, jobject thiz, jobject event,
    jint action, jint keyCode, jint metaState,
    jint repeatCount, jlong downTime, jlong eventTime
) {
    if (g_modEnabled.load() && g_useKeyboardKey.load() && action == 0 && repeatCount == 0) {
        if (keyCode == AKEYCODE_INSERT || keyCode == AKEYCODE_SHIFT_RIGHT) {
            g_showMenu.store(!g_showMenu.load());
            return JNI_TRUE;
        }
    }
    return orig_KeyEvent_fromJava(env, thiz, event, action, keyCode, metaState, repeatCount, downTime, eventTime);
}

void SyncLeviFloatingButton(ll::mod::NativeMod& self, bool show) {
    if (show) {
        [[maybe_unused]] auto ok = pl::modmenu::ButtonBuilder(kButtonId, "Admin Panel")
            .modId(self.getId())
            .moduleId(kModuleId)
            .label("ADM")
            .behavior(pl::modmenu::ButtonBehavior::Click)
            .onEvent([](std::string_view, pl::modmenu::ButtonEvent event, float) {
                if (event == pl::modmenu::ButtonEvent::Click) {
                    g_showMenu.store(!g_showMenu.load());
                }
            })
            .registerButton();
    } else {
        pl::modmenu::unregisterButton(kButtonId);
    }
}
void RenderAdminOverlay(int width, int height) {
    if (!g_modEnabled.load() || !g_showMenu.load()) return;

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplAndroid_NewFrame();
    ImGui::NewFrame();

    bool show = g_showMenu.load();
    ImGui::SetNextWindowSize(ImVec2(400, 420), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Admin Ultimate Panel", &show)) {
        if (ImGui::BeginTabBar("AdminTabs")) {

            if (ImGui::BeginTabItem("Features")) {
                ImGui::Text("Engine & Admin Toggles:");
                ImGui::Separator();

                bool edu = g_eduMode.load();
                if (ImGui::Checkbox("Education Mode (Chemistry/Items)", &edu)) g_eduMode.store(edu);

                bool preview = g_previewMode.load();
                if (ImGui::Checkbox("Preview Mode (Beta Features)", &preview)) g_previewMode.store(preview);

                bool tunnel = g_adminTunnelView.load();
                if (ImGui::Checkbox("Anti-XRay Tunnel View (Spectator)", &tunnel)) {
                    g_adminTunnelView.store(tunnel);
                    ExecuteMinecraftCommand(tunnel ? "/gamemode spectator @s" : "/gamemode creative @s");
                }
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Commands")) {
                ImGui::Text("Run Custom Command:");
                ImGui::Separator();

                ImGui::SetNextItemWidth(-1);
                ImGui::InputText("##cmd_input", g_cmdBuffer, IM_ARRAYSIZE(g_cmdBuffer));

                if (ImGui::Button("Execute Command", ImVec2(180, 40))) {
                    ExecuteMinecraftCommand(g_cmdBuffer);
                }
                ImGui::SameLine();
                if (ImGui::Button("Clear", ImVec2(80, 40))) {
                    memset(g_cmdBuffer, 0, sizeof(g_cmdBuffer));
                }

                ImGui::Spacing();
                ImGui::Text("Quick Commands:");
                if (ImGui::Button("Debug Stick", ImVec2(120, 35))) ExecuteMinecraftCommand("/give @s debug_stick 1");
                ImGui::SameLine();
                if (ImGui::Button("Clear Weather", ImVec2(120, 35))) ExecuteMinecraftCommand("/weather clear");
                ImGui::SameLine();
                if (ImGui::Button("Day Time", ImVec2(100, 35))) ExecuteMinecraftCommand("/time set day");

                if (!g_cmdHistory.empty()) {
                    ImGui::Spacing();
                    ImGui::Text("Recent Commands (Tap to reuse):");
                    for (size_t i = 0; i < g_cmdHistory.size(); ++i) {
                        if (ImGui::Selectable(g_cmdHistory[i].c_str())) {
                            strncpy(g_cmdBuffer, g_cmdHistory[i].c_str(), sizeof(g_cmdBuffer) - 1);
                        }
                    }
                }
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Settings")) {
                ImGui::Text("Menu Controls:");
                ImGui::Separator();

                bool floatBtn = g_useFloatingBtn.load();
                if (ImGui::Checkbox("LeviLauncher Floating Button", &floatBtn)) {
                    g_useFloatingBtn.store(floatBtn);
                    SyncLeviFloatingButton(clange_me::ClangeMeMod::instance().getSelf(), floatBtn);
                }

                bool kbKey = g_useKeyboardKey.load();
                if (ImGui::Checkbox("Keyboard Shortcut (Insert / R-Shift)", &kbKey)) g_useKeyboardKey.store(kbKey);

                ImGui::Spacing();
                ImGui::Text("FPS: %.1f", ImGui::GetIO().Framerate);
                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }
    }
    ImGui::End();
    g_showMenu.store(show);

    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

EGLBoolean hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    EGLint width = 0, height = 0;
    eglQuerySurface(dpy, surface, EGL_WIDTH, &width);
    eglQuerySurface(dpy, surface, EGL_HEIGHT, &height);

    if (!g_imguiInitialized && width > 0 && height > 0) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        ImGui::StyleColorsDark();
        ImGui::GetStyle().ScaleAllSizes(2.2f);

        ImGui_ImplAndroid_Init(nullptr);
        ImGui_ImplOpenGL3_Init("#version 300 es");
        g_imguiInitialized = true;
    }

    if (g_imguiInitialized) RenderAdminOverlay(width, height);
    return orig_eglSwapBuffers(dpy, surface);
}

} // namespace

namespace clange_me {

ClangeMeMod& ClangeMeMod::instance() {
    static ClangeMeMod inst;
    return inst;
}

ClangeMeMod::ClangeMeMod() : mSelf(*ll::mod::NativeMod::current()) {}

bool ClangeMeMod::load() {
    return true;
}

bool ClangeMeMod::enable() {
    g_addrSwapBuffers = dlsym(RTLD_DEFAULT, "eglSwapBuffers");
    if (g_addrSwapBuffers) {
        pl::memory::hook(g_addrSwapBuffers, reinterpret_cast<void*>(&hook_eglSwapBuffers), reinterpret_cast<void**>(&orig_eglSwapBuffers), pl::memory::PriorityNormal);
    }

    g_addrKeyEvent = dlsym(RTLD_DEFAULT, "GameActivityKeyEvent_fromJava");
    if (g_addrKeyEvent) {
        pl::memory::hook(g_addrKeyEvent, reinterpret_cast<void*>(&hook_KeyEvent_fromJava), reinterpret_cast<void**>(&orig_KeyEvent_fromJava), pl::memory::PriorityNormal);
    }

    g_addrEduMode = dlsym(RTLD_DEFAULT, "Java_com_mojang_minecraftpe_MainActivity_isEduMode");
    if (g_addrEduMode) {
        pl::memory::hook(g_addrEduMode, reinterpret_cast<void*>(&hook_isEduMode), reinterpret_cast<void**>(&orig_isEduMode), pl::memory::PriorityNormal);
    }

    g_addrPreview = dlsym(RTLD_DEFAULT, "Java_com_mojang_minecraftpe_MainActivity_isPreview");
    if (g_addrPreview) {
        pl::memory::hook(g_addrPreview, reinterpret_cast<void*>(&hook_isPreview), reinterpret_cast<void**>(&orig_isPreview), pl::memory::PriorityNormal);
    }

    bool registered = pl::modmenu::ModuleBuilder(kModuleId, "Admin Ultimate")
        .modId(getSelf().getId())
        .description("Admin Panel with Custom Commands & Inspection")
        .defaultEnabled(true)
        .config("show_floating", "Show Floating Button", pl::modmenu::ConfigType::Toggle, "true")
        .config("kb_shortcut", "Keyboard Shortcut (Insert/R-Shift)", pl::modmenu::ConfigType::Toggle, "true")
        .config("edu_mode", "Education Edition Mode", pl::modmenu::ConfigType::Toggle, "false")
        .onToggle([](std::string_view, bool enabled) {
            g_modEnabled.store(enabled);
        })
        .onConfigChanged([this](std::string_view, std::string_view key, std::string_view value) {
            bool isOn = (value == "true" || value == "1");
            if (key == "show_floating") {
                g_useFloatingBtn.store(isOn);
                SyncLeviFloatingButton(getSelf(), isOn);
            } else if (key == "kb_shortcut") {
                g_useKeyboardKey.store(isOn);
            } else if (key == "edu_mode") {
                g_eduMode.store(isOn);
            }
        })
        .registerModule();

    if (registered && g_useFloatingBtn.load()) {
        SyncLeviFloatingButton(getSelf(), true);
    }

    return true;
}

bool ClangeMeMod::disable() {
    pl::modmenu::unregisterButton(kButtonId);
    pl::modmenu::unregisterModule(kModuleId);

    if (g_addrSwapBuffers) pl::memory::unhook(g_addrSwapBuffers, reinterpret_cast<void*>(&hook_eglSwapBuffers));
    if (g_addrKeyEvent) pl::memory::unhook(g_addrKeyEvent, reinterpret_cast<void*>(&hook_KeyEvent_fromJava));
    if (g_addrEduMode) pl::memory::unhook(g_addrEduMode, reinterpret_cast<void*>(&hook_isEduMode));
    if (g_addrPreview) pl::memory::unhook(g_addrPreview, reinterpret_cast<void*>(&hook_isPreview));
    return true;
}

bool ClangeMeMod::unload() {
    return true;
}

} // namespace clange_me
