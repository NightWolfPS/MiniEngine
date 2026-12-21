#pragma once
#include "Renderer.hpp"
#include "imgui.h"
#include <map>
#include <sstream>

// Экран меню (ui/<имя>.ui): фон, выравнивание и список элементов (кнопки, надписи, поля ввода, картинки).
// Кнопки выполняют действия (action): запуск игры, пауза, выход и т.д. — см. kActions.
struct UIElem {
    std::string type = "button";      // button | label | spacer | input | image
    std::string text = "Button", action = "none", target, id, label;
    // text: надпись / значение поля по умолчанию; target: сцена, экран или путь к картинке; id: имя переменной поля; label: подпись поля
    float size = 1.f, w = 320.f, h = 52.f;   // size — множитель размера шрифта; w,h — размеры кнопки/картинки/отступа
    glm::vec3 color{1.f}, bg{0.2f, 0.45f, 0.85f};
};
struct UIScreen {
    std::string name, image, align = "center", valign = "center";
    glm::vec4 bg{0.05f, 0.06f, 0.09f, 1.f}; float spacing = 14.f;
    std::vector<UIElem> els;

    bool load(const std::string& path) {
        std::string data; if (!vfs::read(path, data)) return false;
        std::istringstream f(data); std::string line; els.clear();
        while (std::getline(f, line)) {
            std::istringstream s(line); std::string t; s >> t;
            if (t == "bg") { std::string v; s >> v; glm::vec4 c(0.f, 0.f, 0.f, 1.f); std::sscanf(v.c_str(), "%f,%f,%f,%f", &c.x, &c.y, &c.z, &c.w); bg = c; }
            else if (t == "image") { std::string v; s >> v; image = Scene::dec(v); }
            else if (t == "align") s >> align; else if (t == "valign") s >> valign; else if (t == "spacing") s >> spacing;
            else if (t == "el") {
                UIElem e; std::string w;
                while (s >> w) {
                    auto p = w.find('='); if (p == std::string::npos) continue; std::string k = w.substr(0, p), v = w.substr(p + 1);
                    if (k == "type") e.type = v; else if (k == "text") e.text = Scene::dec(v); else if (k == "action") e.action = v;
                    else if (k == "target") e.target = Scene::dec(v); else if (k == "id") e.id = Scene::dec(v); else if (k == "label") e.label = Scene::dec(v);
                    else if (k == "size") e.size = std::stof(v); else if (k == "w") e.w = std::stof(v); else if (k == "h") e.h = std::stof(v);
                    else if (k == "color") e.color = Scene::v3(v); else if (k == "bg") e.bg = Scene::v3(v);
                }
                els.push_back(e);
            }
        }
        return true;
    }
    void save(const std::string& path) const {
        std::ofstream f(path); char b[160];
        std::snprintf(b, sizeof b, "bg %g,%g,%g,%g", bg.x, bg.y, bg.z, bg.w);
        f << "ui 1\n" << b << "\nimage " << Scene::enc(image) << "\nalign " << align << "\nvalign " << valign << "\nspacing " << spacing << "\n";
        for (auto& e : els)
            f << "el type=" << e.type << " text=" << Scene::enc(e.text) << " action=" << e.action << " target=" << Scene::enc(e.target)
              << " id=" << Scene::enc(e.id) << " label=" << Scene::enc(e.label) << " size=" << e.size << " w=" << e.w << " h=" << e.h
              << " color=" << Scene::s3(e.color) << " bg=" << Scene::s3(e.bg) << "\n";
    }
};

// Действия кнопок
//   start_game  — одиночная игра на сцене target (пусто = стартовая сцена проекта)
//   host_game   — игра + сервер для друзей (listen-server) на сцене target
//   join_game   — подключиться к серверу, адрес берётся из поля ввода с id "ip"
//   resume      — закрыть меню паузы        restart — начать текущий уровень заново
//   main_menu   — выйти в главное меню      open_menu — открыть экран target
//   toggle_fullscreen — полный экран        quit — выйти из игры
inline const char* kActions[] = {"none", "start_game", "host_game", "join_game", "resume", "restart", "main_menu", "open_menu", "toggle_fullscreen", "quit"};
inline const int kActionCount = 10;

// Шрифты меню: крупный шрифт для заголовков (если в fonts/ есть .ttf), иначе стандартный масштабируется
struct UIFonts { ImFont* menu = nullptr; float base = 24.f / 13.f; };
inline UIFonts g_uiFonts;

// Рисует экран на весь вьюпорт. interactive=false — только показ (предпросмотр в редакторе).
// Возвращает true, если нажата кнопка: действие и цель в act/tgt.
inline bool drawScreen(UIScreen& sc, Renderer& R, std::unordered_map<std::string, std::string>& vars, bool interactive, std::string& act, std::string& tgt) {
    ImGuiViewport* vp = ImGui::GetMainViewport(); bool hit = false;
    ImGui::SetNextWindowPos(vp->Pos); ImGui::SetNextWindowSize(vp->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0)); ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f); ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(sc.bg.x, sc.bg.y, sc.bg.z, sc.bg.w));
    ImGui::Begin("##uiscreen", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav);
    if (!sc.image.empty()) ImGui::GetWindowDrawList()->AddImage((ImTextureID)(intptr_t)R.texture(sc.image), vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y));
    if (g_uiFonts.menu) ImGui::PushFont(g_uiFonts.menu);
    float W = vp->Size.x, H = vp->Size.y;
    auto scale = [&](float s) { ImGui::SetWindowFontScale(s * g_uiFonts.base); };
    auto height = [&](UIElem& e) -> float {
        if (e.type == "label") { scale(e.size); return ImGui::CalcTextSize(e.text.c_str()).y; }
        if (e.type == "input") { scale(e.size); float lh = 0; if (!e.label.empty()) { scale(e.size * 0.7f); lh = ImGui::CalcTextSize(e.label.c_str()).y + 4; scale(e.size); } return lh + ImGui::GetFrameHeight(); }
        return e.h;   // button, spacer, image
    };
    float total = 0; for (size_t i = 0; i < sc.els.size(); i++) total += height(sc.els[i]) + (i ? sc.spacing : 0);
    float y = sc.valign == "top" ? 60.f : std::max(20.f, (H - total) / 2);
    for (size_t i = 0; i < sc.els.size(); i++) {
        UIElem& e = sc.els[i]; float h = height(e), w = e.w;
        if (e.type == "label") { scale(e.size); w = ImGui::CalcTextSize(e.text.c_str()).x; }
        float x = sc.align == "left" ? 80.f : sc.align == "right" ? W - 80.f - w : (W - w) / 2;
        ImGui::PushID((int)i);
        if (e.type == "label") {
            scale(e.size); ImGui::SetCursorPos(ImVec2(x, y)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(e.color.x, e.color.y, e.color.z, 1)); ImGui::TextUnformatted(e.text.c_str()); ImGui::PopStyleColor();
        } else if (e.type == "button") {
            scale(e.size); ImGui::SetCursorPos(ImVec2(x, y));
            ImVec4 b(e.bg.x, e.bg.y, e.bg.z, 1);
            ImGui::PushStyleColor(ImGuiCol_Button, b); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(std::min(1.f, b.x * 1.25f + 0.05f), std::min(1.f, b.y * 1.25f + 0.05f), std::min(1.f, b.z * 1.25f + 0.05f), 1));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(b.x * 0.75f, b.y * 0.75f, b.z * 0.75f, 1)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(e.color.x, e.color.y, e.color.z, 1));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.f);
            if (ImGui::Button(e.text.c_str(), ImVec2(e.w, e.h)) && interactive) { act = e.action; tgt = e.target; hit = true; }
            ImGui::PopStyleVar(); ImGui::PopStyleColor(4);
        } else if (e.type == "input") {
            std::string id = e.id.empty() ? "input" + std::to_string(i) : e.id;
            if (!vars.count(id)) vars[id] = e.text;
            float cy = y;
            if (!e.label.empty()) { scale(e.size * 0.7f); ImGui::SetCursorPos(ImVec2(x, cy)); ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(e.color.x, e.color.y, e.color.z, 0.8f)); ImGui::TextUnformatted(e.label.c_str()); ImGui::PopStyleColor(); cy += ImGui::GetTextLineHeight() + 4; }
            scale(e.size); ImGui::SetCursorPos(ImVec2(x, cy)); ImGui::SetNextItemWidth(e.w);
            char buf[256]; std::snprintf(buf, sizeof buf, "%s", vars[id].c_str());
            if (ImGui::InputText("##v", buf, sizeof buf)) vars[id] = buf;
        } else if (e.type == "image") {
            ImGui::SetCursorPos(ImVec2(x, y)); if (!e.target.empty()) ImGui::Image((ImTextureID)(intptr_t)R.texture(e.target), ImVec2(e.w, e.h));
        }
        ImGui::PopID(); y += h + sc.spacing;
    }
    if (g_uiFonts.menu) ImGui::PopFont();
    ImGui::End(); ImGui::PopStyleColor(); ImGui::PopStyleVar(3);
    return hit;
}
