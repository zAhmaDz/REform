// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>

#include <nlohmann/json.hpp>

#include "common/logging/log.h"
#include "common/path_util.h"
#include "deformers/creator_map.h"

namespace Deformers {

Vec3 operator+(const Vec3& a, const Vec3& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
Vec3 operator-(const Vec3& a, const Vec3& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
Vec3 operator*(const Vec3& a, float b) {
    return {a[0] * b, a[1] * b, a[2] * b};
}
float Dot(const Vec3& a, const Vec3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
float Length(const Vec3& a) {
    return std::sqrt(Dot(a, a));
}
Vec3 Normalize(const Vec3& a) {
    const float length = Length(a);
    return length > 0 ? a * (1 / length) : a;
}
Quat operator*(const Quat& a, const Quat& b) {
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
            a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
            a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}
Quat Inverse(const Quat& q) {
    return {-q[0], -q[1], -q[2], q[3]};
}
Vec3 Rotate(const Quat& q, const Vec3& v) {
    const Vec3 u{q[0], q[1], q[2]};
    const Vec3 t = Cross(u, v) * 2.0f;
    return v + t * q[3] + Cross(u, t);
}
Quat AxisRotation(const Vec3& axis, float angle) {
    const Vec3 v = axis * std::sin(angle / 2);
    return {v[0], v[1], v[2], std::cos(angle / 2)};
}

using enum Category;

constexpr std::array Items{
    CatalogItem{"azt_platform_butte", "Battle Butte", Whole, CatalogItem::Level},
    CatalogItem{"azt_platform_a", "Arid Arches", Whole, CatalogItem::Level},
    CatalogItem{"azt_platform_two_caves", "Prickly Peak", Whole, CatalogItem::Level},
    CatalogItem{"run_platform_b", "Panic Plateau", Whole, CatalogItem::Level},
    CatalogItem{"run_platform_c", "Chaotic Caverns", Whole, CatalogItem::Level},
    CatalogItem{"cir_platform_carousel", "Crazy Carousel", Whole, CatalogItem::Level},
    CatalogItem{"cir_platform_big_top", "Big Top", Whole, CatalogItem::Level},
    CatalogItem{"cir_platform_tents", "Tipsy Tents", Whole, CatalogItem::Level},
    CatalogItem{"run_platform_formball", "Form Ball Arena", Whole, CatalogItem::Level},
    CatalogItem{"tut_platform_a", "Training ground", Whole, CatalogItem::Level},

    CatalogItem{"run_stone_a_stack_a", "Stone tower", Nature},
    CatalogItem{"run_stone_a_stack_a_short", "Stone tower, short", Nature},
    CatalogItem{"run_stone_a_stack_b", "Stone pillar", Nature},
    CatalogItem{"run_stone_a_stack_b_short", "Stone pillar, short", Nature},
    CatalogItem{"azt_cactus_a_single", "Small cactus", Nature},
    CatalogItem{"azt_cactus_a_double", "Double cactus", Nature},
    CatalogItem{"azt_cactus_a_triple", "Triple cactus", Nature},

    CatalogItem{"cir_pedestal_a_stack_tall_a", "Tall pedestal A", Circus},
    CatalogItem{"cir_pedestal_a_stack_tall_b", "Tall pedestal B", Circus},
    CatalogItem{"cir_pedestal_a_stack_mid_a", "Pedestal A", Circus},
    CatalogItem{"cir_pedestal_a_stack_mid_b", "Pedestal B", Circus},
    CatalogItem{"cir_pedestal_a_stack_short_a", "Short pedestal A", Circus},
    CatalogItem{"cir_pedestal_a_stack_short_b", "Short pedestal B", Circus},
    CatalogItem{"cir_pedestal_a_stack_short_c", "Short pedestal C", Circus},
    CatalogItem{"cir_pedestal_a_stack_short_d", "Short pedestal D", Circus},
    CatalogItem{"cir_balloon_a_rig", "Bouncy balloon", Circus, CatalogItem::Object,
                "actor|bouncer"},
    CatalogItem{"cir_balloon_a_long_rig", "Bouncy balloon, tied", Circus, CatalogItem::Object,
                "actor|bouncer|fixed"},

    CatalogItem{"tst_phy_breakables_a_misc_wall_lrg", "Big wall", Walls, CatalogItem::Object,
                CatalogItem::Breakable, true},
    CatalogItem{"tst_phy_breakables_a_misc_bouncewall_sm", "Bouncy wall", Walls,
                CatalogItem::Object, CatalogItem::Breakable, true},
    CatalogItem{"tst_phy_breakables_a_misc_bouncefloor_sm", "Bouncy floor", Walls,
                CatalogItem::Object, CatalogItem::Breakable, true},
    CatalogItem{"tst_phy_breakables_a_misc_glassfloor_sm", "Glass floor", Walls},

    CatalogItem{"prp_package_delivery_a_rig", "Package", Pieces},
    CatalogItem{"run_stone_a_stack_a_block_a", "Stone block A", Pieces},
    CatalogItem{"run_stone_a_stack_a_block_b", "Stone block B", Pieces},
    CatalogItem{"run_stone_a_stack_a_block_c", "Stone block C", Pieces},
    CatalogItem{"run_stone_a_stack_b_block_a", "Stone block D", Pieces},
    CatalogItem{"run_stone_a_stack_b_block_b", "Stone block E", Pieces},
    CatalogItem{"run_stone_a_stack_b_block_c", "Stone block F", Pieces},
    CatalogItem{"cir_pedestal_a_block_a", "Pedestal piece A", Pieces},
    CatalogItem{"cir_pedestal_a_block_b", "Pedestal piece B", Pieces},
    CatalogItem{"cir_pedestal_a_block_c", "Pedestal piece C", Pieces},
    CatalogItem{"cir_pedestal_a_block_d", "Pedestal piece D", Pieces},
    CatalogItem{"cir_pedestal_a_block_e", "Pedestal piece E", Pieces},
    CatalogItem{"cir_pedestal_a_block_f", "Pedestal piece F", Pieces},
    CatalogItem{"cir_pedestal_a_block_star_a", "Star A", Pieces},
    CatalogItem{"cir_pedestal_a_block_star_b", "Star B", Pieces},
    CatalogItem{"azt_cactus_a_single_dynamic_a", "Loose cactus A", Pieces},
    CatalogItem{"azt_cactus_a_double_dynamic_a", "Loose cactus B", Pieces},
    CatalogItem{"azt_cactus_a_double_dynamic_b", "Loose cactus C", Pieces},
    CatalogItem{"azt_cactus_a_triple_dynamic_a", "Loose cactus D", Pieces},
    CatalogItem{"azt_cactus_a_triple_dynamic_b", "Loose cactus E", Pieces},
    CatalogItem{"azt_cactus_a_triple_dynamic_c", "Loose cactus F", Pieces},

    CatalogItem{"ful_power_shotgun_breakable", "Shotgun", Abilities},
    CatalogItem{"ful_power_bouncybomb_breakable", "Bouncy bomb", Abilities},
    CatalogItem{"ful_power_megabomb_breakable", "Mega bomb", Abilities},
    CatalogItem{"ful_power_stickybomb_breakable", "Sticky bomb", Abilities},
    CatalogItem{"ful_power_rampage_breakable", "Rampage", Abilities},
    CatalogItem{"ful_power_blast_breakable", "Blast", Abilities},
    CatalogItem{"ful_power_cloak_breakable", "Cloak", Abilities},
    CatalogItem{"ful_power_magnet_breakable", "Magnet", Abilities},
    CatalogItem{"ful_power_speed_breakable", "Speed", Abilities},
    CatalogItem{"ful_power_alliancebeacon_breakable", "Alliance beacon", Abilities},
    CatalogItem{"ful_power_shield_breakable", "Shield", Abilities},
    CatalogItem{"ful_power_breakable", "Random ability", Abilities},

    CatalogItem{"goal_blue", "Blue goal", Soccer, CatalogItem::Goal},
    CatalogItem{"goal_orange", "Orange goal", Soccer, CatalogItem::Goal},
    CatalogItem{"ball", "Ball start", Soccer, CatalogItem::Marker},
    CatalogItem{"run_netting_a_long_straight_a", "Net, straight", Soccer, CatalogItem::Visual},
    CatalogItem{"run_netting_a_long_corner_a", "Net, long corner", Soccer, CatalogItem::Visual},
    CatalogItem{"run_netting_a_short_corner_a", "Net, short corner", Soccer, CatalogItem::Visual},

    CatalogItem{"start", "Start of any player", Starts, CatalogItem::Marker},
    CatalogItem{"start_blue", "Start of the blue team", Starts, CatalogItem::Marker},
    CatalogItem{"start_orange", "Start of the orange team", Starts, CatalogItem::Marker},

    CatalogItem{"prp_banner_team_a_blue", "Blue banner", Decoration, CatalogItem::Visual},
    CatalogItem{"prp_banner_team_a_orange", "Orange banner", Decoration, CatalogItem::Visual},
    CatalogItem{"cir_trim_a_bigtop_flag_rig", "Flag", Decoration, CatalogItem::Visual},
    CatalogItem{"cir_trim_a_bigtop_top_rig", "Tent trim, small", Decoration, CatalogItem::Visual},
    CatalogItem{"cir_trim_a_bigtop_mid_interior_rig", "Tent trim, inside", Decoration,
                CatalogItem::Visual},
    CatalogItem{"cir_trim_a_bigtop_mid_exterior_rig", "Tent trim, outside", Decoration,
                CatalogItem::Visual},
    CatalogItem{"cir_trim_a_bigtop_bottom_rig", "Tent trim, large", Decoration,
                CatalogItem::Visual},
    CatalogItem{"cir_wire_a_bigtop_interior_rig", "Lights, inside", Decoration,
                CatalogItem::Visual},
    CatalogItem{"cir_wire_a_bigtop_exterior", "Lights, outside", Decoration, CatalogItem::Visual},
    CatalogItem{"cir_wire_a_tents_a_rig", "Lights A", Decoration, CatalogItem::Visual},
    CatalogItem{"cir_wire_a_tents_b_rig", "Lights B", Decoration, CatalogItem::Visual},
    CatalogItem{"cir_wire_a_tents_c_rig", "Lights C", Decoration, CatalogItem::Visual},
    CatalogItem{"cir_wire_a_tents_d_rig", "Lights D", Decoration, CatalogItem::Visual},
};

std::span<const CatalogItem> Catalog() {
    return Items;
}

const CatalogItem* FindItem(std::string_view asset) {
    const auto it = std::ranges::find(Items, asset, &CatalogItem::asset);
    return it != Items.end() ? &*it : nullptr;
}

bool CanBreak(std::string_view asset) {
    const CatalogItem* item = FindItem(asset);
    return item && item->kind == CatalogItem::Object && item->category != Abilities &&
           std::string_view{item->type} == CatalogItem::Breakable;
}

std::span<const Arena> Arenas() {
    static constexpr std::array Known{
        Arena{"azt_platform_butte", "Battle Butte", 3},
        Arena{"azt_platform_a", "Arid Arches", 19},
        Arena{"azt_platform_two_caves", "Prickly Peak", 9},
        Arena{"run_platform_b", "Panic Plateau", 5},
        Arena{"run_platform_c", "Chaotic Caverns", 15},
        Arena{"cir_platform_carousel", "Crazy Carousel", 5},
        Arena{"cir_platform_big_top", "Big Top", 21},
        Arena{"cir_platform_tents", "Tipsy Tents", 19},
        Arena{"run_platform_formball", "Form Ball Arena", 34},
        Arena{"tut_platform_a", "Training ground", 2},
    };
    return Known;
}

std::span<const Mode> Modes() {
    static constexpr std::array Known{
        Mode{"deathmatch", "Deathmatch"},
        Mode{"team_deathmatch", "Team Deathmatch"},
        Mode{"form_ball", "Form Ball (soccer)"},
    };
    return Known;
}

bool CustomMap::HasGoals() const {
    return std::ranges::any_of(objects, [](const MapObject& object) {
        return object.asset == "goal_blue" || object.asset == "goal_orange";
    });
}

bool IsArena(std::string_view asset) {
    const CatalogItem* item = FindItem(asset);
    return item && item->kind == CatalogItem::Level;
}

bool HasRoomFor(const CustomMap& map, std::string_view arena) {
    // The host of an online match needs all of it twice, and crashed with 430 MiB.
    constexpr u32 MaxArenas = 16;
    constexpr u32 MaxSize = 270;
    const auto size_of = [](std::string_view asset) {
        const auto it = std::ranges::find_if(
            Arenas(), [&](const Arena& known) { return asset == known.platform; });
        return it != Arenas().end() ? it->size : 0;
    };
    u32 count = 0;
    u32 size = size_of(map.platform) + size_of(arena);
    for (const auto& object : map.objects) {
        if (IsArena(object.asset)) {
            ++count;
            size += size_of(object.asset);
        }
    }
    return count < MaxArenas && size <= MaxSize;
}

std::filesystem::path MapFolder() {
    return Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "maps";
}

static std::filesystem::path MapPath(const std::string& name) {
    return MapFolder() / std::filesystem::path{std::u8string{name.begin(), name.end()} + u8".json"};
}

std::string CleanMapName(const std::string& wanted) {
    std::string name;
    for (const char c : wanted) {
        if (static_cast<u8>(c) >= 0x20 && !std::strchr("<>:\"/\\|?*", c)) {
            name += c;
        }
    }
    while (!name.empty() && (name.back() == ' ' || name.back() == '.')) {
        name.pop_back();
    }
    name.erase(0, name.find_first_not_of(' '));
    return name.empty() ? "My map" : name;
}

std::string FreeMapName(const std::string& wanted) {
    const std::string clean = CleanMapName(wanted);
    std::string name = clean;
    std::error_code error;
    for (u32 i = 2; std::filesystem::exists(MapPath(name), error); ++i) {
        name = clean + " " + std::to_string(i);
    }
    return name;
}

std::vector<std::string> ListMaps() {
    std::vector<std::string> names;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator{MapFolder(), error}) {
        if (entry.path().extension() == ".json") {
            const auto name = entry.path().stem().u8string();
            names.emplace_back(name.begin(), name.end());
        }
    }
    std::ranges::sort(names);
    return names;
}

std::optional<CustomMap> LoadMap(const std::string& name) {
    std::ifstream file{MapPath(name)};
    const auto json = nlohmann::json::parse(file, nullptr, false);
    if (!json.is_object()) {
        return std::nullopt;
    }
    CustomMap map;
    map.name = name;
    try {
        map.platform = json.value("arena", map.platform);
        map.mode = json.value("mode", map.mode);
        map.ground = json.value("ground", map.ground);
        map.drops = json.value("drops", map.drops);
        map.disasters = json.value("disasters", map.disasters);
        map.respawn = std::min(json.value("respawn", 0u), 600u);
        for (const auto& entry : json.at("objects")) {
            MapObject object;
            object.asset = entry.at("asset");
            object.position = entry.at("position");
            object.rotation = entry.value("rotation", object.rotation);
            object.unbreakable = entry.value("unbreakable", false);
            const auto& r = object.rotation;
            const float size = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2] + r[3] * r[3]);
            const bool is_name = std::ranges::all_of(
                object.asset, [](unsigned char c) { return std::isalnum(c) || c == '_'; });
            if (!(size > 0.01f && size < 100) || !(Length(object.position) < 20000) ||
                object.asset.empty() || object.asset.size() >= 64 || !is_name) {
                continue;
            }
            if (map.objects.size() >= MaxObjects) {
                break;
            }
            if (IsArena(object.asset) && !HasRoomFor(map, object.asset)) {
                continue;
            }
            for (float& value : object.rotation) {
                value /= size;
            }
            map.objects.push_back(object);
        }
    } catch (const nlohmann::json::exception& e) {
        LOG_ERROR(Core, "The map {} can't be read: {}", name, e.what());
        return std::nullopt;
    }
    // The file may come from somebody else.
    if (!std::ranges::contains(Arenas(), map.platform,
                               [](const Arena& a) { return std::string{a.platform}; }) ||
        !std::ranges::contains(Modes(), map.mode,
                               [](const Mode& m) { return std::string{m.type}; })) {
        return std::nullopt;
    }
    return map;
}

bool SaveMap(const CustomMap& map) {
    nlohmann::ordered_json json;
    json["format"] = 1;
    json["arena"] = map.platform;
    json["mode"] = map.mode;
    json["ground"] = map.ground;
    json["drops"] = map.drops;
    json["disasters"] = map.disasters;
    json["respawn"] = map.respawn;
    json["objects"] = nlohmann::ordered_json::array();
    for (const auto& object : map.objects) {
        json["objects"].push_back({{"asset", object.asset},
                                   {"position", object.position},
                                   {"rotation", object.rotation}});
        if (object.unbreakable) {
            json["objects"].back()["unbreakable"] = true;
        }
    }
    std::error_code error;
    std::filesystem::create_directories(MapFolder(), error);
    // Never leaves a file that is only half written.
    const auto path = MapPath(map.name);
    auto new_path = path;
    new_path += ".new";
    std::ofstream file{new_path};
    file << json.dump(1);
    file.close();
    if (!file) {
        return false;
    }
    std::filesystem::rename(new_path, path, error);
    return !error;
}

bool DeleteMap(const std::string& name) {
    // Keeps a copy, in case it was a mistake.
    std::error_code error;
    auto backup = MapPath(name);
    backup += ".deleted";
    std::filesystem::rename(MapPath(name), backup, error);
    return !error;
}

} // namespace Deformers
