// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <map>
#include <mutex>

#include "deformers/creator_map.h"

namespace Deformers {

/// Shape of an object, for its outline and picture.
struct Mesh {
    std::vector<Vec3> vertices;
    std::vector<std::array<u32, 3>> triangles;
    std::vector<std::array<u32, 2>> edges; ///< Only those that matter for the shape.
    Vec3 low{}, high{};

    /// Middle of the bottom if the shape is far from the origin of the object, or else the origin.
    Vec3 Anchor() const;
};

struct EditorCamera {
    Vec3 position{0, 60, -120};
    float yaw = 0;
    float pitch = -0.35f;
    float fov = 1.8f; ///< Horizontal

    Quat Rotation() const;
    Vec3 Forward() const;
    Vec3 Right() const;
    Vec3 Up() const;
};

/// What the player does until the game asks for it.
struct EditorInput {
    float x{}, y{}, wheel{};
    bool left{}, right{}, middle{};
    std::vector<u32> keys; ///< Scancodes that were pressed.
};

enum class Session { None, Edit, Play };

struct Editor {
    std::mutex mutex; ///< For everything here.

    Session session{};
    bool ready{};     ///< The arena is there.
    bool testing{};   ///< Playing the map that is edited.
    bool menu{};      ///< The cursor is free.
    bool browser{};   ///< The list of maps is open, in the menu of the game.
    CustomMap map;
    bool dirty{};
    float since_save{};

    EditorInput input;
    EditorCamera camera;

    std::optional<MapObject> held; ///< Object that follows the crosshair.
    bool held_is_new{};            ///< From the list, there can be more of it.
    float height{};                ///< Above the ground
    float distance = 60;
    bool floating{};               ///< Ignores the ground.
    bool snap = true;
    float grid = 5;
    u32 pointed{};                 ///< Key of the object under the crosshair, or 0.
    std::vector<std::string> recent;

    std::vector<std::vector<MapObject>> undo, redo;
    std::map<u64, Mesh> meshes; ///< By symbol
    u32 next_key = 1;
    std::string message;
    float message_time{};
    u32 loading{}; ///< Objects whose shape isn't known yet.

    // Wishes of the menus.
    bool rebuild{};
    bool leave{};

    MapObject* Find(u32 key);
    void Remember();
    void Undo();
    void Redo();
    void Take(const std::string& asset);
    void Drop();
    void Say(std::string text);
    const Mesh* MeshOf(std::string_view asset) const;
    bool TakesInput() const {
        return browser || (session == Session::Edit && ready && !testing);
    }
};

Editor& GetEditor();

u64 GameSymbol(std::string_view name);

/// Opens a match for one player to edit the map in.
void EditMap(CustomMap map);
/// Opens a lobby whose matches use the map.
void PlayMap(CustomMap map);
/// Whether the game shows its menus, where a map can be opened.
bool CanOpenMap();

void AddCreatorLayer();

} // namespace Deformers
