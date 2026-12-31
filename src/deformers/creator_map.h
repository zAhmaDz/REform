// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/types.h"

namespace Deformers {

using Vec3 = std::array<float, 3>;
using Quat = std::array<float, 4>; // x, y, z, w

Vec3 operator+(const Vec3& a, const Vec3& b);
Vec3 operator-(const Vec3& a, const Vec3& b);
Vec3 operator*(const Vec3& a, float b);
float Dot(const Vec3& a, const Vec3& b);
Vec3 Cross(const Vec3& a, const Vec3& b);
float Length(const Vec3& a);
Vec3 Normalize(const Vec3& a);
Quat operator*(const Quat& a, const Quat& b);
Quat Inverse(const Quat& q);
Vec3 Rotate(const Quat& q, const Vec3& v);
Quat AxisRotation(const Vec3& axis, float angle);

enum class Category : u32 {
    Whole,
    Nature,
    Circus,
    Walls,
    Pieces,
    Abilities,
    Soccer,
    Starts,
    Decoration
};
constexpr std::array CategoryNames{"Whole arenas",   "Rocks & cacti", "Circus",
                                   "Walls & floors", "Loose pieces",  "Abilities",
                                   "Soccer",         "Start points",  "Decoration"};

/// What a map is built from.
struct CatalogItem {
    enum Kind : u32 {
        Object, ///< Created by the host, solid for everybody.
        Visual, ///< Only the players' side of the game has it.
        Goal,   ///< Scores when the ball gets in.
        Marker, ///< Nothing to see in a match.
        Level,  ///< A whole arena, which a map can only have once.
    };
    const char* asset; ///< Name in the game, or our own one for goals and markers.
    const char* name;
    Category category;
    Kind kind = Object;
    /// The game makes something breakable, and adds "compound", if its type doesn't say so yet.
    static constexpr const char* Breakable = "actor|npc";
    const char* type = Breakable;
    bool unbreakable = false; ///< Unless the player changes it.
};
std::span<const CatalogItem> Catalog();
const CatalogItem* FindItem(std::string_view asset);
/// Whether the map decides if and for how long it breaks. Abilities have to, to be taken.
bool CanBreak(std::string_view asset);

/// Size of the box that the ball has to enter. The goal opens towards +z, its floor is at y = 0.
constexpr Vec3 GoalSize{60.0f, 32.0f, 16.0f};

struct MapObject {
    std::string asset;
    Vec3 position{};
    Quat rotation{0, 0, 0, 1};
    bool unbreakable{};
    u32 key{}; ///< Tells the objects apart while editing.
    bool operator==(const MapObject&) const = default;
};

struct Arena {
    const char* platform;
    const char* name;
    u32 size; ///< Memory in MiB that the physics needs for it.
};
std::span<const Arena> Arenas();

struct Mode {
    const char* type;
    const char* name;
};
std::span<const Mode> Modes();

/// With 300 of them the game never got back to the lobby after a match.
constexpr size_t MaxObjects = 200;

struct CustomMap {
    std::string name;
    std::string platform = "azt_platform_butte";
    std::string mode = "deathmatch";
    bool ground = true;     ///< Or else there is only the scenery of the arena.
    bool drops = true;      ///< Abilities and strands that fall from the sky.
    bool disasters = false; ///< Events like a tilting arena.
    u32 respawn = 0;        ///< Seconds until broken objects return, or 0 for never.
    std::vector<MapObject> objects;

    bool HasGoals() const;
};

bool IsArena(std::string_view asset);
/// More arenas would be too much for a match online.
bool HasRoomFor(const CustomMap& map, std::string_view arena);

std::filesystem::path MapFolder();
std::vector<std::string> ListMaps();
std::optional<CustomMap> LoadMap(const std::string& name);
bool SaveMap(const CustomMap& map);
bool DeleteMap(const std::string& name);
/// A name that can be used for a file and isn't taken.
std::string FreeMapName(const std::string& wanted);
std::string CleanMapName(const std::string& wanted);

} // namespace Deformers
