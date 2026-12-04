// The Max Payne look for the project's Dear ImGui screens (MaxPayneLauncher.exe and the photo mode panel in the DX11
// driver): black, white and the red of the game's logo (#d02830, from the startup dialog bitmap's palette), hard
// edges, and the Windows fonts closest to the game's (its own are bitmaps in its data): Impact for titles (the logo's
// heavy condensed lettering), a narrow sans for the text (Liberation Sans Narrow / Arial Narrow, else Bahnschrift /
// Segoe UI).
#pragma once
#include <windows.h>
#include <string>
#include "imgui.h"

namespace mpstyle {

inline const ImVec4 kRed(0.816f, 0.157f, 0.188f, 1), kRedHover(0.92f, 0.22f, 0.25f, 1), kRedDark(0.45f, 0.07f, 0.09f, 1);
inline const ImVec4 kWhite(0.93f, 0.92f, 0.90f, 1), kGrey(0.55f, 0.55f, 0.55f, 1);

struct Fonts {
    ImFont *body = nullptr, *title = nullptr, *big = nullptr;
};

// a font from the Windows font folder: the first of the names that exists
inline ImFont* font(const char* const* names, int n, float px)
{
    char dir[MAX_PATH];
    GetWindowsDirectoryA(dir, MAX_PATH);
    for (int i = 0; i < n; ++i) {
        std::string p = std::string(dir) + "\\Fonts\\" + names[i];
        if (GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES)
            if (ImFont* f = ImGui::GetIO().Fonts->AddFontFromFileTTF(p.c_str(), px)) return f;
    }
    ImFontConfig c;
    c.SizePixels = px;
    return ImGui::GetIO().Fonts->AddFontDefault(&c);
}

// body px = the text size; the first font added is ImGui's default
inline Fonts load_fonts(float body)
{
    static const char* text[] = {"LiberationSansNarrow-Regular.ttf", "ARIALN.TTF", "bahnschrift.ttf", "segoeui.ttf"};
    static const char* title[] = {"impact.ttf", "ariblk.ttf"};
    static const char* bold[] = {"LiberationSansNarrow-Bold.ttf", "ARIALNB.TTF", "impact.ttf", "segoeuib.ttf"};
    Fonts f;
    f.body = font(text, 4, body);
    f.title = font(title, 2, body * 2.4f);
    f.big = font(bold, 4, body * 1.26f);
    return f;
}

// windowBg: alpha of the window background (1 for the launcher; the photo panel lets the picture show through)
inline void apply(float scale, float windowBg = 1.f)
{
    ImGuiStyle& st = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    st.ScaleAllSizes(scale);
    st.WindowPadding = ImVec2(16 * scale, 16 * scale);
    st.FramePadding = ImVec2(8 * scale, 5 * scale);
    st.ItemSpacing = ImVec2(10 * scale, 8 * scale);
    st.FrameRounding = st.TabRounding = st.GrabRounding = st.ScrollbarRounding = st.WindowRounding = st.ChildRounding =
        st.PopupRounding = 0;  // hard edges, like the comics
    st.FrameBorderSize = 1;
    st.WindowBorderSize = 1;
    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0, 0, 0, windowBg);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = ImVec4(0.06f, 0.06f, 0.06f, 0.98f);
    c[ImGuiCol_Text] = kWhite;
    c[ImGuiCol_TextDisabled] = kGrey;
    c[ImGuiCol_Border] = ImVec4(0.30f, 0.30f, 0.30f, 1);
    c[ImGuiCol_FrameBg] = ImVec4(0.09f, 0.09f, 0.09f, 1);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.06f, 0.07f, 1);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.28f, 0.07f, 0.08f, 1);
    c[ImGuiCol_TitleBg] = ImVec4(0, 0, 0, 1);
    c[ImGuiCol_TitleBgActive] = kRed;
    c[ImGuiCol_TitleBgCollapsed] = ImVec4(0, 0, 0, 1);
    c[ImGuiCol_Button] = ImVec4(0.14f, 0.14f, 0.14f, 1);
    c[ImGuiCol_ButtonHovered] = kRedDark;
    c[ImGuiCol_ButtonActive] = kRed;
    c[ImGuiCol_Header] = kRedDark;
    c[ImGuiCol_HeaderHovered] = ImVec4(0.6f, 0.11f, 0.14f, 1);
    c[ImGuiCol_HeaderActive] = kRed;
    c[ImGuiCol_CheckMark] = kRed;
    c[ImGuiCol_SliderGrab] = kRed;
    c[ImGuiCol_SliderGrabActive] = kRedHover;
    c[ImGuiCol_Tab] = ImVec4(0.08f, 0.08f, 0.08f, 1);
    c[ImGuiCol_TabHovered] = kRedDark;
    c[ImGuiCol_TabActive] = kRed;
    c[ImGuiCol_TabUnfocused] = c[ImGuiCol_Tab];
    c[ImGuiCol_TabUnfocusedActive] = kRed;
    c[ImGuiCol_Separator] = ImVec4(0.25f, 0.25f, 0.25f, 1);
    c[ImGuiCol_ResizeGrip] = ImVec4(0.25f, 0.25f, 0.25f, 0.6f);
    c[ImGuiCol_ResizeGripHovered] = kRedDark;
    c[ImGuiCol_ResizeGripActive] = kRed;
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.12f, 0.12f, 0.12f, 1);
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.035f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0.5f);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.25f, 0.25f, 0.25f, 1);
    c[ImGuiCol_ScrollbarGrabHovered] = kRedDark;
    c[ImGuiCol_ScrollbarGrabActive] = kRed;
}

}  // namespace mpstyle
