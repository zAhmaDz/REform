// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

#include <fmt/format.h>
#include <imgui.h>

#include "deformers/creator_editor.h"
#include "deformers/port_settings.h"
#include "imgui/imgui_layer.h"

namespace Deformers {

namespace {

constexpr ImU32 Orange = IM_COL32(255, 176, 32, 255);
constexpr ImU32 Blue = IM_COL32(70, 160, 255, 255);
constexpr ImU32 Green = IM_COL32(120, 255, 170, 255);
constexpr ImU32 White = IM_COL32(255, 255, 255, 255);
constexpr ImU32 Panel = IM_COL32(34, 20, 58, 235);

/// From the arena to the window.
struct Projection {
    Vec3 position, forward, right, up;
    float center_x, center_y, scale;

    Projection(const EditorCamera& camera, ImVec2 window)
        : position{camera.position}, forward{camera.Forward()}, right{camera.Right()},
          up{camera.Up()}, center_x{window.x / 2}, center_y{window.y / 2} {
        // The picture keeps its shape, with black bars if the window has another one.
        const auto& s = Settings();
        const float width = std::min(
            window.x, window.y * static_cast<float>(s.render_width) / s.render_height);
        scale = width / 2 / std::tan(camera.fov / 2);
    }

    void Line(ImDrawList* list, const Vec3& a, const Vec3& b, ImU32 color, float width) const {
        constexpr float Near = 0.5f;
        Vec3 from = a - position;
        Vec3 to = b - position;
        const float da = Dot(from, forward), db = Dot(to, forward);
        if (da < Near && db < Near) {
            return;
        }
        if (da < Near) {
            from = from + (to - from) * ((Near - da) / (db - da));
        } else if (db < Near) {
            to = to + (from - to) * ((Near - db) / (da - db));
        }
        list->AddLine(Point(from), Point(to), color, width);
    }
    bool Sees(const Vec3& p) const {
        return Dot(p - position, forward) > 1;
    }
    ImVec2 operator()(const Vec3& p) const {
        return Point(p - position);
    }

private:
    ImVec2 Point(const Vec3& d) const {
        const float depth = std::max(Dot(d, forward), 0.01f);
        return {center_x + Dot(d, right) / depth * scale, center_y - Dot(d, up) / depth * scale};
    }
};

void DrawBox(ImDrawList* list, const Projection& project, const MapObject& object,
             const Vec3& low, const Vec3& high, ImU32 color, float width) {
    const auto corner = [&](u32 i) {
        const Vec3 p{i & 1 ? high[0] : low[0], i & 2 ? high[1] : low[1], i & 4 ? high[2] : low[2]};
        return object.position + Rotate(object.rotation, p);
    };
    for (u32 i = 0; i < 8; ++i) {
        for (u32 bit = 1; bit < 8; bit <<= 1) {
            if ((i & bit) == 0) {
                project.Line(list, corner(i), corner(i | bit), color, width);
            }
        }
    }
}

ImU32 ColorOf(const std::string& asset) {
    return asset.ends_with("_blue") ? Blue : asset.ends_with("_orange") ? Orange : Green;
}

void DrawOutline(ImDrawList* list, const Projection& project, const Editor& editor,
                 const MapObject& object, ImU32 color, float width) {
    const CatalogItem* item = FindItem(object.asset);
    if (item && item->kind == CatalogItem::Goal) {
        const Vec3 half = GoalSize * 0.5f;
        DrawBox(list, project, object, {-half[0], 0, -half[2]}, {half[0], GoalSize[1], half[2]},
                color, width);
        const Vec3 way = object.position + Rotate(object.rotation, {0, 0, half[2] + 15});
        project.Line(list, object.position, way, color, width); // where the field is
    } else if (item && item->kind == CatalogItem::Marker) {
        DrawBox(list, project, object, {-4, 0, -4}, {4, 8, 4}, color, width);
    } else if (const Mesh* mesh = editor.MeshOf(object.asset)) {
        std::vector<Vec3> points(mesh->vertices.size());
        std::ranges::transform(mesh->vertices, points.begin(), [&](const Vec3& vertex) {
            return object.position + Rotate(object.rotation, vertex);
        });
        for (const auto& [a, b] : mesh->edges) {
            project.Line(list, points[a], points[b], color, width);
        }
    } else if (item && item->kind == CatalogItem::Level) {
        DrawBox(list, project, object, {-90, -30, -90}, {90, 10, 90}, color, width);
    } else {
        DrawBox(list, project, object, {-6, 0, -6}, {6, 12, 6}, color, width);
    }
}

void Label(ImDrawList* list, ImVec2 at, const std::string& text, ImU32 color, float size) {
    const ImVec2 area = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0, text.c_str());
    at.x -= area.x / 2;
    list->AddRectFilled({at.x - size * 0.4f, at.y - size * 0.15f},
                        {at.x + area.x + size * 0.4f, at.y + area.y + size * 0.15f},
                        IM_COL32(20, 12, 36, 190), size * 0.3f);
    list->AddText(ImGui::GetFont(), size, at, color, text.c_str());
}

/// The shape of an object, seen from the front and above, in a square of size 1.
struct Picture {
    struct Triangle {
        std::array<ImVec2, 3> points;
        float light;
        float depth;
    };
    std::vector<Triangle> triangles;
    /// Rows of the same brightness instead, for large shapes.
    struct Row {
        float x, y, end;
        float light;
    };
    std::vector<Row> rows;
    static constexpr u32 Rows = 72;

    /// Draws the triangles into rows.
    void Simplify() {
        std::vector<float> light(Rows * Rows);
        for (const auto& t : triangles) { // the nearest one is the last
            const auto [a, b, c] = t.points;
            const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
            if (std::abs(area) < 1e-9f) {
                continue;
            }
            const auto first = [](float v) {
                return static_cast<u32>(std::clamp(v * Rows, 0.0f, Rows - 1.0f));
            };
            for (u32 y = first(std::min({a.y, b.y, c.y})); y <= first(std::max({a.y, b.y, c.y}));
                 ++y) {
                for (u32 x = first(std::min({a.x, b.x, c.x}));
                     x <= first(std::max({a.x, b.x, c.x})); ++x) {
                    const ImVec2 p{(x + 0.5f) / Rows, (y + 0.5f) / Rows};
                    const float u = ((p.x - a.x) * (c.y - a.y) - (p.y - a.y) * (c.x - a.x)) / area;
                    const float v = ((b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x)) / area;
                    if (u >= -0.02f && v >= -0.02f && u + v <= 1.02f) {
                        light[y * Rows + x] = std::round(t.light * 20) / 20;
                    }
                }
            }
        }
        for (u32 y = 0; y < Rows; ++y) {
            for (u32 x = 0; x < Rows;) {
                const u32 start = x;
                const float value = light[y * Rows + x];
                while (x < Rows && light[y * Rows + x] == value) {
                    ++x;
                }
                if (value > 0) {
                    rows.push_back({static_cast<float>(start) / Rows, static_cast<float>(y) / Rows,
                                    static_cast<float>(x) / Rows, value});
                }
            }
        }
        triangles.clear();
    }
};

Picture MakePicture(const Mesh& mesh) {
    Picture picture;
    const Quat view = AxisRotation({1, 0, 0}, 0.45f) * AxisRotation({0, 1, 0}, 0.6f);
    const Vec3 middle = (mesh.low + mesh.high) * 0.5f;
    std::vector<Vec3> points;
    float size = 0.01f;
    for (const auto& vertex : mesh.vertices) {
        points.push_back(Rotate(view, vertex - middle));
        size = std::max({size, std::abs(points.back()[0]), std::abs(points.back()[1])});
    }
    const Vec3 sun = Normalize({0.4f, 0.8f, 0.45f});
    for (const auto& t : mesh.triangles) {
        const Vec3 &a = points[t[0]], &b = points[t[1]], &c = points[t[2]];
        const Vec3 normal = Normalize(Cross(b - a, c - a));
        const auto place = [size](const Vec3& p) {
            return ImVec2{0.5f + p[0] / size * 0.44f, 0.5f - p[1] / size * 0.44f};
        };
        picture.triangles.push_back({{place(a), place(b), place(c)},
                                     0.45f + 0.55f * std::abs(Dot(normal, sun)),
                                     a[2] + b[2] + c[2]});
    }
    std::ranges::sort(picture.triangles, {}, &Picture::Triangle::depth);
    if (picture.triangles.size() > 2000) {
        picture.Simplify();
    }
    return picture;
}

ImU32 Shade(ImU32 color, float light) {
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
    return ImGui::ColorConvertFloat4ToU32({c.x * light, c.y * light, c.z * light, 1});
}

ImU32 CategoryColor(const CatalogItem& item) {
    if (item.kind == CatalogItem::Goal || item.kind == CatalogItem::Marker) {
        return ColorOf(item.asset);
    }
    switch (item.category) {
    case Category::Whole:
        return std::strncmp(item.asset, "azt", 3) == 0   ? IM_COL32(225, 140, 90, 255)
               : std::strncmp(item.asset, "cir", 3) == 0 ? IM_COL32(235, 90, 85, 255)
               : std::strncmp(item.asset, "run", 3) == 0 ? IM_COL32(135, 190, 110, 255)
                                                         : IM_COL32(110, 180, 230, 255);
    case Category::Nature:
        return std::strstr(item.asset, "cactus") ? IM_COL32(110, 190, 80, 255)
                                                 : IM_COL32(200, 180, 150, 255);
    case Category::Circus:
        return IM_COL32(235, 90, 85, 255);
    case Category::Walls:
        return IM_COL32(250, 150, 60, 255);
    case Category::Abilities:
        return IM_COL32(190, 110, 255, 255);
    default:
        return IM_COL32(190, 190, 205, 255);
    }
}

void DrawPicture(ImDrawList* list, const Editor& editor, const CatalogItem& item, ImVec2 at,
                 float size) {
    static std::unordered_map<std::string, Picture> pictures;
    const ImU32 color = CategoryColor(item);
    if (const Mesh* mesh = editor.MeshOf(item.asset)) {
        auto it = pictures.find(item.asset);
        if (it == pictures.end()) {
            it = pictures.emplace(item.asset, MakePicture(*mesh)).first;
        }
        for (const auto& t : it->second.triangles) {
            const auto p = [&](u32 i) {
                return ImVec2{at.x + t.points[i].x * size, at.y + t.points[i].y * size};
            };
            list->AddTriangleFilled(p(0), p(1), p(2), Shade(color, t.light));
        }
        for (const auto& row : it->second.rows) {
            list->AddRectFilled({at.x + row.x * size, at.y + row.y * size},
                                {at.x + row.end * size, at.y + row.y * size + size / Picture::Rows + 0.5f},
                                Shade(color, row.light));
        }
        return;
    }
    const auto p = [&](float x, float y) { return ImVec2{at.x + x * size, at.y + y * size}; };
    const std::string_view asset = item.asset;
    if (item.kind == CatalogItem::Goal) {
        list->AddRect(p(0.12f, 0.28f), p(0.88f, 0.76f), color, 0, 0, size * 0.05f);
        for (float x = 0.24f; x < 0.85f; x += 0.13f) {
            list->AddLine(p(x, 0.28f), p(x, 0.76f), color);
        }
        for (float y = 0.4f; y < 0.75f; y += 0.12f) {
            list->AddLine(p(0.12f, y), p(0.88f, y), color);
        }
    } else if (item.kind == CatalogItem::Level) {
        // An island, until its shape is known.
        const std::array rock{p(0.1f, 0.4f), p(0.9f, 0.4f), p(0.68f, 0.66f), p(0.58f, 0.92f),
                              p(0.42f, 0.92f), p(0.32f, 0.66f)};
        list->AddConvexPolyFilled(rock.data(), static_cast<int>(rock.size()), Shade(color, 0.6f));
        list->AddEllipseFilled(p(0.5f, 0.4f), {size * 0.4f, size * 0.15f}, color);
        list->AddEllipseFilled(p(0.5f, 0.36f), {size * 0.2f, size * 0.06f}, Shade(color, 1.2f));
    } else if (asset == "ball") {
        list->AddCircleFilled(p(0.5f, 0.5f), size * 0.3f, White);
        list->AddNgonFilled(p(0.5f, 0.5f), size * 0.12f, IM_COL32(40, 30, 60, 255), 5);
    } else if (asset.starts_with("start")) {
        list->AddTriangleFilled(p(0.22f, 0.45f), p(0.5f, 0.85f), p(0.78f, 0.45f), color);
        list->AddRectFilled(p(0.4f, 0.15f), p(0.6f, 0.46f), color);
    } else if (asset.contains("netting")) {
        for (float d = 0.15f; d < 0.9f; d += 0.12f) {
            list->AddLine(p(d, 0.2f), p(d, 0.8f), color);
            list->AddLine(p(0.15f, 0.05f + d * 0.8f), p(0.85f, 0.05f + d * 0.8f), color);
        }
    } else {
        const ImU32 banner = ColorOf(item.asset);
        list->AddRectFilled(p(0.32f, 0.12f), p(0.68f, 0.72f), banner);
        list->AddTriangleFilled(p(0.32f, 0.72f), p(0.68f, 0.72f), p(0.5f, 0.88f), banner);
    }
}

class CreatorLayer final : public ImGui::Layer {
public:
    void Draw() override {
        auto& editor = GetEditor();
        CustomMap open;
        Session session{};
        {
            std::scoped_lock lock{editor.mutex};
            scale = ImGui::GetIO().DisplaySize.y / 1080 * 1.15f;
            const bool cursor = editor.browser || (editor.TakesInput() && editor.menu);
            if (cursor != had_cursor) {
                ImGui::GetIO().MouseDrawCursor = had_cursor = cursor;
            }
            if (editor.browser) {
                Style style{scale};
                session = DrawBrowser(editor, open);
            } else if (editor.session == Session::Edit && editor.ready) {
                DrawEditor(editor);
            } else if (editor.session == Session::None && CanOpenMap() && Settings().show_creator) {
                Label(ImGui::GetForegroundDrawList(),
                      {ImGui::GetIO().DisplaySize.x / 2, 14 * scale}, "F6  Map creator", White,
                      17 * scale);
            }
        }
        if (session == Session::Edit) {
            EditMap(std::move(open));
        } else if (session == Session::Play) {
            PlayMap(std::move(open));
        }
    }

private:
    struct Style {
        explicit Style(float scale) {
            ImGui::PushStyleColor(ImGuiCol_WindowBg, Panel);
            ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(120, 80, 190, 255));
            ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(92, 56, 160, 255));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(128, 80, 215, 255));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(255, 160, 30, 255));
            ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(62, 40, 104, 255));
            ImGui::PushStyleColor(ImGuiCol_CheckMark, Orange);
            ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(92, 56, 160, 255));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(128, 80, 215, 255));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{16 * scale, 14 * scale});
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2{10 * scale, 7 * scale});
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2{8 * scale, 8 * scale});
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8 * scale);
        }
        ~Style() {
            ImGui::PopStyleVar(4);
            ImGui::PopStyleColor(9);
        }
    };

    static constexpr ImGuiWindowFlags Fixed =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking;

    void FontSize(float pixels) const {
        ImGui::SetWindowFontScale(1);
        ImGui::SetWindowFontScale(pixels * scale / ImGui::GetFontSize());
    }

    template <typename List>
    static void Choose(const char* label, std::string& value, const List& list,
                       const char* (*key)(const typename List::value_type&)) {
        const char* shown = value.c_str();
        for (const auto& entry : list) {
            if (value == key(entry)) {
                shown = entry.name;
            }
        }
        if (ImGui::BeginCombo(label, shown)) {
            for (const auto& entry : list) {
                if (ImGui::Selectable(entry.name, value == key(entry))) {
                    value = key(entry);
                }
            }
            ImGui::EndCombo();
        }
    }

    Session DrawBrowser(Editor& editor, CustomMap& open) {
        const ImVec2 window = ImGui::GetIO().DisplaySize;
        const ImVec2 size{860 * scale, 660 * scale};
        ImGui::SetNextWindowPos({(window.x - size.x) / 2, (window.y - size.y) / 2});
        ImGui::SetNextWindowSize(size);
        Session session{};
        if (ImGui::Begin("Map creator", nullptr, Fixed)) {
            if (ImGui::IsWindowAppearing()) {
                maps = ListMaps();
                asked.clear();
            }
            FontSize(30);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(Orange), "MAP CREATOR");
            FontSize(21);
            ImGui::TextUnformatted("Build your own arena, then play it alone, on one screen or online.");
            ImGui::Separator();

            ImGui::TextUnformatted("New map");
            ImGui::PushItemWidth(270 * scale);
            ImGui::InputTextWithHint("Name", "My map", name, sizeof(name));
            Choose("Arena", arena, Arenas(), +[](const Arena& a) { return a.platform; });
            ImGui::SameLine();
            Choose("Mode", mode, Modes(), +[](const Mode& m) { return m.type; });
            ImGui::PopItemWidth();
            ImGui::Checkbox("Only the scenery, I build the ground myself", &empty);
            if (ImGui::Button("Build it", {200 * scale, 0})) {
                open = {
                    .name = FreeMapName(name), .platform = arena, .mode = mode, .ground = !empty};
                session = Session::Edit;
            }
            ImGui::Separator();

            ImGui::TextUnformatted("My maps");
            if (ImGui::BeginChild("maps", {0, -46 * scale})) {
                if (maps.empty()) {
                    ImGui::TextDisabled("Nothing here yet.");
                }
                for (const auto& map : std::vector{maps}) {
                    ImGui::PushID(map.c_str());
                    if (ImGui::Button("Play")) {
                        session = Session::Play;
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Edit")) {
                        session = Session::Edit;
                    }
                    ImGui::SameLine();
                    if (ImGui::Button(asked == map ? "Really?" : "Delete")) {
                        if (asked == map) {
                            DeleteMap(map);
                            maps = ListMaps();
                        } else {
                            asked = map;
                        }
                    }
                    ImGui::SameLine();
                    ImGui::TextUnformatted(map.c_str());
                    ImGui::PopID();
                    if (session != Session::None && open.name.empty()) {
                        if (auto loaded = LoadMap(map)) {
                            open = std::move(*loaded);
                        } else {
                            error = "This map can't be read";
                            session = Session::None;
                        }
                    }
                }
            }
            ImGui::EndChild();
            if (ImGui::Button("Close (F6)")) {
                editor.browser = false;
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(error.c_str());
        }
        ImGui::End();
        return session;
    }

    void DrawEditor(Editor& editor) {
        const ImVec2 window = ImGui::GetIO().DisplaySize;
        ImDrawList* list = ImGui::GetForegroundDrawList();
        const float text = 20 * scale;
        if (editor.testing) {
            Label(ImGui::GetForegroundDrawList(), {window.x / 2, window.y - 34 * scale},
                  "Testing the map.   F5  back to building", Orange, text);
            return;
        }
        if (!editor.menu) {
            DrawGuides(list, editor, window);
        }
        DrawBar(editor, window, text);
        if (editor.menu) {
            Style style{scale};
            DrawCatalog(editor, window);
            DrawSettings(editor, window);
        }
    }

    /// Shows what can't be seen in the match itself.
    void DrawGuides(ImDrawList* list, const Editor& editor, ImVec2 window) const {
        const Projection project{editor.camera, window};
        const float line = std::max(1.0f, 1.6f * scale);
        for (const auto& object : editor.map.objects) {
            const CatalogItem* item = FindItem(object.asset);
            if (object.key == editor.pointed) {
                DrawOutline(list, project, editor, object, Orange, line * 1.5f);
            } else if (item && (item->kind == CatalogItem::Goal ||
                                item->kind == CatalogItem::Marker)) {
                DrawOutline(list, project, editor, object, ColorOf(object.asset), line);
            }
            if (item && item->kind == CatalogItem::Marker && project.Sees(object.position)) {
                Label(list, project(object.position + Vec3{0, 12, 0}), item->name,
                      ColorOf(object.asset), 14 * scale);
            }
        }
        const MapObject* shown = nullptr;
        for (const auto& object : editor.map.objects) {
            if (object.key == editor.pointed) {
                shown = &object;
            }
        }
        shown = editor.held ? &*editor.held : shown;
        if (shown) {
            const CatalogItem* item = FindItem(shown->asset);
            const bool can_break = !item || item->kind == CatalogItem::Object;
            Label(list, {window.x / 2, window.y / 2 + 26 * scale},
                  fmt::format("{}{}", item ? item->name : "Part of the arena",
                              !can_break            ? ""
                              : shown->unbreakable ? "  (unbreakable)"
                                                    : "  (can break)"),
                  White, 16 * scale);
        }
        if (editor.held) {
            DrawOutline(list, project, editor, *editor.held, Green, line * 1.4f);
        }
        list->AddCircle({window.x / 2, window.y / 2}, 5 * scale, White, 0, 2 * scale);
    }

    void DrawBar(Editor& editor, ImVec2 window, float text) {
        ImDrawList* list = ImGui::GetForegroundDrawList();
        // The game has its points in the middle.
        const std::string state =
            fmt::format("{}     {} objects     Grid {}     {}", editor.map.name,
                        editor.map.objects.size(), editor.snap ? "on" : "off",
                        editor.dirty ? "..." : "Saved");
        const float width = ImGui::GetFont()->CalcTextSizeA(text, FLT_MAX, 0, state.c_str()).x;
        Label(list, {24 * scale + width / 2, 14 * scale}, state, White, text);
        const std::string keys =
            editor.held
                ? "Click  place     Right click  cancel     Wheel  turn     Shift+Wheel / Z+Wheel  "
                  "tilt     Ctrl+Wheel  height     F  in the air     B  unbreakable     G  grid"
                : "WASD  fly     Space / X  up, down     Click  take     C  copy     R  remove     B  unbreakable     "
                  "Ctrl+Z  undo     Tab  objects     F5  test";
        Label(list, {window.x / 2, window.y - 34 * scale}, keys, White, text);
        if (editor.message_time > 0) {
            Label(list, {window.x / 2, 130 * scale}, editor.message, Orange, text * 1.2f);
        }

        const float size = 58 * scale;
        const float space = 6 * scale;
        const auto count = static_cast<float>(editor.recent.size());
        float x = (window.x - count * (size + space)) / 2;
        const float y = window.y - 48 * scale - size;
        for (size_t i = 0; i < editor.recent.size(); ++i, x += size + space) {
            const CatalogItem* item = FindItem(editor.recent[i]);
            const bool in_hand = editor.held && editor.held->asset == editor.recent[i];
            list->AddRectFilled({x, y}, {x + size, y + size}, Panel, 8 * scale);
            list->AddRect({x, y}, {x + size, y + size},
                          in_hand ? Orange : IM_COL32(120, 80, 190, 255), 8 * scale, 0,
                          2 * scale);
            if (item) {
                DrawPicture(list, editor, *item, {x, y}, size);
            }
            list->AddText(ImGui::GetFont(), 14 * scale, {x + 5 * scale, y + 2 * scale}, White,
                          std::to_string(i + 1).c_str());
        }
    }

    void DrawCatalog(Editor& editor, ImVec2 window) {
        ImGui::SetNextWindowPos({24 * scale, 60 * scale});
        ImGui::SetNextWindowSize({710 * scale, window.y - 200 * scale});
        if (ImGui::Begin("Objects", nullptr, Fixed)) {
            FontSize(18);
            for (u32 i = 0; i < CategoryNames.size(); ++i) {
                const bool chosen = category == static_cast<Category>(i);
                if (i % 5 != 0) {
                    ImGui::SameLine();
                }
                ImGui::PushStyleColor(ImGuiCol_Button, chosen ? IM_COL32(225, 135, 20, 255)
                                                              : IM_COL32(92, 56, 160, 255));
                if (ImGui::Button(CategoryNames[i], {126 * scale, 0})) {
                    category = static_cast<Category>(i);
                }
                ImGui::PopStyleColor();
            }
            ImGui::Separator();
            if (ImGui::BeginChild("items")) {
                const ImVec2 size{126 * scale, 146 * scale};
                u32 column = 0;
                for (const auto& item : Catalog()) {
                    if (item.category != category) {
                        continue;
                    }
                    if (column++ % 5 != 0) {
                        ImGui::SameLine();
                    }
                    ImGui::PushID(item.asset);
                    const ImVec2 at = ImGui::GetCursorScreenPos();
                    if (ImGui::Button("##item", size)) {
                        editor.Take(item.asset);
                        editor.menu = false;
                    }
                    ImDrawList* list = ImGui::GetWindowDrawList();
                    DrawPicture(list, editor, item, {at.x + 10 * scale, at.y + 2 * scale},
                                106 * scale);
                    const float text = 17 * scale;
                    const ImVec2 area =
                        ImGui::GetFont()->CalcTextSizeA(text, FLT_MAX, size.x, item.name);
                    list->AddText(ImGui::GetFont(), text,
                                  {at.x + (size.x - area.x) / 2, at.y + 107 * scale}, White,
                                  item.name, nullptr, size.x);
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();
        }
        ImGui::End();
    }

    void DrawSettings(Editor& editor, ImVec2 window) {
        const float width = 380 * scale;
        ImGui::SetNextWindowPos({window.x - width - 24 * scale, 60 * scale});
        ImGui::SetNextWindowSize({width, 0});
        if (ImGui::Begin("Map", nullptr, Fixed)) {
            FontSize(24);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(Orange), "%s",
                               editor.map.name.c_str());
            FontSize(20);
            const std::string before = editor.map.mode;
            Choose("Mode", editor.map.mode, Modes(), +[](const Mode& m) { return m.type; });
            editor.dirty |= before != editor.map.mode;
            if (before != editor.map.mode) {
                editor.Say("The new mode counts from the next start of the map");
            }
            editor.dirty |= ImGui::Checkbox("Ground of the arena", &editor.map.ground);
            editor.dirty |= ImGui::Checkbox("Falling abilities", &editor.map.drops);
            editor.dirty |= ImGui::Checkbox("Disasters", &editor.map.disasters);
            int respawn = static_cast<int>(editor.map.respawn);
            if (ImGui::SliderInt("##respawn", &respawn, 0, 120,
                                 respawn ? "Broken objects return after %d s"
                                         : "Broken objects stay broken")) {
                editor.map.respawn = static_cast<u32>(std::clamp(respawn, 0, 600));
                editor.dirty = editor.rebuild = true;
            }
            ImGui::Separator();
            ImGui::Checkbox("Grid (G)", &editor.snap);
            ImGui::SliderFloat("Size", &editor.grid, 1, 20, "%.0f");
            ImGui::Separator();
            const ImVec2 wide{-1, 0};
            if (ImGui::Button("Test the map (F5)", wide)) {
                editor.testing = editor.rebuild = true;
                editor.menu = false;
            }
            if (ImGui::Button("Save (Ctrl+S)", wide)) {
                editor.dirty = !SaveMap(editor.map);
                editor.Say(editor.dirty ? "The map can't be saved" : "Saved");
            }
            if (ImGui::Button("Undo (Ctrl+Z)", wide)) {
                editor.Undo();
            }
            if (ImGui::Button("Remove everything", wide)) {
                editor.Remember();
                editor.map.objects.clear();
            }
            if (ImGui::Button("Continue building (Tab)", wide)) {
                editor.menu = false;
            }
            if (ImGui::Button("Save and leave", wide)) {
                editor.leave = true;
            }
        }
        ImGui::End();
    }

    float scale = 1;
    bool had_cursor{};
    Category category{};
    std::vector<std::string> maps;
    std::string asked; // the map whose removal has to be confirmed
    std::string error;
    char name[48]{};
    std::string arena = "azt_platform_butte";
    std::string mode = "deathmatch";
    bool empty{};
};

} // namespace

void AddCreatorLayer() {
    static CreatorLayer layer;
    ImGui::Layer::AddLayer(&layer);
}

} // namespace Deformers
