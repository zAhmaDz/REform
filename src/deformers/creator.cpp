// SPDX-FileCopyrightText: Copyright 2026 Deformers Port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>

#include <SDL3/SDL.h>
#include <fmt/format.h>
#include <imgui.h>

#include "common/assert.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "deformers/creator.h"
#include "deformers/creator_editor.h"
#include "deformers/game_code.h"
#include "deformers/online.h"
#include "deformers/port_settings.h"
#include "imgui/renderer/imgui_core.h"

namespace Deformers {

// Addresses in version 1.05 of the game.
constexpr std::array<u32, 3> UpdateMatchCalls{0x3698a1, 0x496b89, 0x498922};
constexpr u32 UpdateMatch = 0x477c10;
constexpr u32 SpawnEntity = 0x428340;
constexpr u32 SpawnBallCall = 0x46d96d;
constexpr std::array<u32, 2> PlaceEntityCalls{0x4263f8, 0x426435}; // for the objects of an arena
constexpr u32 PlaceEntity = 0x427b30; // also creates what only the players have
constexpr u32 NameSymbol = 0x4278e0;  // makes a name known to everybody
constexpr u32 DestroyEntity = 0x4130c0;
constexpr std::array<u32, 2> FindStartCalls{0x43f80d, 0x46aef1};
constexpr u32 FindStart = 0x4359e0;
constexpr u32 GoalHandlerUse = 0x421734; // lea rsi, OnGoal
constexpr u32 OnGoal = 0x5e6670;
constexpr std::array<u32, 2> ShowViewCalls{0x4f338f, 0x543297};
constexpr u32 ShowView = 0x6e7850; // hands the camera of a player to the renderer
constexpr u32 DrawHudCall = 0x54348e;
constexpr u32 DrawHud = 0x5c60d0; // health, points and names of the players
constexpr u32 EndMatch = 0x42f9a0;
constexpr u32 OwnPeer = 0xe27820;
constexpr u32 HostGame = 0xe33410;
constexpr u32 PhysicsSystem = 0xe24e98;
constexpr u32 SymbolTable = 0xe142d0;
constexpr u32 RequestArchive = 0x6571c0;
constexpr u32 GetArchive = 0x656a90; // finishes loading it, or returns nothing yet
constexpr u32 ArchiveLoader = 0xe24ef0;
constexpr u32 ArchiveAllocator = 0xe24b00;
constexpr u32 AllocatorKey = 0xe24b18;
constexpr u32 GetThreadValue = 0x7e6e60;
constexpr u32 SetThreadValue = 0x7e6e90;

// Fields of a match.
constexpr u32 PhysicsScene = 0x2b0;
constexpr u32 ParentWorld = 0x808;
constexpr u32 EntityBuckets = 0x1a0;
constexpr u32 EntityPages = 0x1d8;
constexpr u32 EntitiesPerPage = 0x218;
constexpr u32 NameBuckets = 0x220;
constexpr u32 NamePages = 0x258;
constexpr u32 NamesPerPage = 0x298;
constexpr u32 MatchPlatform = 0x5650;
constexpr u32 MatchState = 0x5a40;
constexpr u32 MatchBall = 0x19288;
constexpr u32 BallDelay = 0x19290; // seconds until there is a new one
enum : s32 { StateLoading = 1, StateRunning = 5 };

// Fields of an entity.
constexpr u32 EntitySize = 0x5a0;
constexpr u32 EntityBody = 0x10;
constexpr u32 EntityPosition = 0x1c;
constexpr u32 EntityAsset = 0x200;
constexpr u32 EntityType = 0x298;

constexpr u32 EntityDurability = 0x558; // number of its record in
constexpr u32 EntityDurabilities = 0x570;
constexpr u32 DurabilitySize = 0x40;

/// How much an object can take.
struct Durability {
    u64 entity;
    float health;
    float full_health;
    std::array<float, 2> respawn_delay;
    s64 lives;
};

// Physics
constexpr u32 SceneSize = 0x1bf8;
constexpr u32 SceneBodies = 0x250;
constexpr u32 SceneBodyCount = 0x278;
constexpr u32 SceneTriggers = 0x350;
constexpr u32 SceneTriggerCount = 0x378;
constexpr u32 BodySize = 0x1018;
constexpr u32 BodyMesh = 0x38;
constexpr u32 BodyVertices = 0x3f0;
constexpr u32 BodyEntity = 0xc78;
constexpr u32 TriangleSize = 0x34;
constexpr u32 TriggerSize = 0x208;

constexpr std::array Archives{"ful_ruins", "ful_aztec", "ful_circus", "ful_tests",
                              "ful_level_essentials"};
constexpr size_t MaxObjects = 400;
constexpr size_t MaxUndo = 200;

static u8* game_image;

template <typename T>
static T& At(void* object, size_t offset) {
    return *reinterpret_cast<T*>(static_cast<u8*>(object) + offset);
}

template <typename Function>
static Function* GameFunction(u32 offset) {
    return reinterpret_cast<Function*>(game_image + offset);
}

u64 GameSymbol(std::string_view name) {
    const auto* table = &At<u64>(game_image, SymbolTable);
    u64 symbol = ~0ull;
    for (const char c : name) {
        const char lower = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
        symbol = symbol << 8 ^ static_cast<u64>(lower) ^ table[symbol >> 56];
    }
    return symbol;
}

static std::ofstream& Log() {
    static std::ofstream file{Common::FS::GetUserPath(Common::FS::PathType::LogDir) /
                              "creator.txt"};
    return file;
}

// ------------------------------------------------------------------------------------------------
// The things of a match

/// The function gets the number of each entity and its fields.
static void ForEachEntity(void* world, const std::function<void(u64, void*)>& function) {
    while (void* parent = At<void*>(world, ParentWorld)) {
        world = parent;
    }
    const u16* buckets = At<const u16*>(world, EntityBuckets);
    u8** pages = At<u8**>(world, EntityPages);
    const u32 per_page = At<u32>(world, EntitiesPerPage);
    if (buckets == nullptr || pages == nullptr || per_page == 0) {
        return;
    }
    for (u32 bucket = 0; bucket < 0x1000; ++bucket) {
        for (u16 index = buckets[bucket]; index != 0xffff;) {
            u8* entry = pages[index / per_page] + index % per_page * EntitySize;
            function(At<u64>(entry, 8), entry + EntityBody);
            index = At<u16>(entry, 0);
        }
    }
}

static void* FindEntity(void* world, u64 id) {
    void* found = nullptr;
    ForEachEntity(world, [&](u64 other, void* entity) {
        if (other == id) {
            found = entity;
        }
    });
    return found;
}

/// Text of a symbol that the match uses, or empty.
static std::string NameOf(void* world, u64 symbol) {
    const u16* buckets = At<const u16*>(world, NameBuckets);
    u8** pages = At<u8**>(world, NamePages);
    const u32 per_page = At<u32>(world, NamesPerPage);
    for (u16 index = buckets[(symbol * 2 & 0x1ffe) / 2]; index != 0xffff;) {
        u8* entry = pages[index / per_page] + index % per_page * 0x90;
        if (At<u64>(entry, 8) == symbol) {
            const char* text = reinterpret_cast<const char*>(entry + 0x10);
            return {text, strnlen(text, 0x7f)};
        }
        index = At<u16>(entry, 0);
    }
    return {};
}

static u64 Spawn(void* world, const std::string& asset, const char* type, const Vec3& position,
                 const Quat& rotation) {
    const u64 symbol =
        GameFunction<u64 PS4_SYSV_ABI(void*, const char*)>(NameSymbol)(world, asset.c_str());
    const Vec3 velocity{}, spin{};
    return GameFunction<u64 PS4_SYSV_ABI(void*, const char*, u64, const char*, const float*,
                                         const float*, const float*, const float*, s32, s32, s32,
                                         s64, s32, s32)>(SpawnEntity)(
        world, "", symbol, type, position.data(), rotation.data(), velocity.data(), spin.data(), 1,
        1, 1, -1, 1, 0);
}

struct Placement {
    u64 asset;
    u64 name;
    u64 unknown;
    Quat rotation;
    Vec3 position;
};

/// Creates something that only the players' side of the game has.
static void SpawnVisual(void* world, const std::string& asset, const Vec3& position,
                        const Quat& rotation) {
    Placement place{
        .asset = GameFunction<u64 PS4_SYSV_ABI(void*, const char*)>(NameSymbol)(world,
                                                                               asset.c_str()),
        .name = ~0ull,
        .rotation = rotation,
        .position = position,
    };
    GameFunction<void PS4_SYSV_ABI(void*, Placement*)>(PlaceEntity)(world, &place);
}

static void Destroy(void* world, u64 id) {
    if (FindEntity(world, id)) {
        GameFunction<void PS4_SYSV_ABI(void*, u64)>(DestroyEntity)(world, id);
    }
}

struct Body {
    u64 entity;
    const Vec3* vertices; ///< Where they are now.
    u64 num_vertices;
    const Vec3* own_vertices;
    const u8* triangles;
    u64 num_triangles;

    std::array<u32, 3> Triangle(u64 index) const {
        std::array<u32, 3> triangle;
        std::memcpy(triangle.data(), triangles + index * TriangleSize, sizeof(triangle));
        return triangle;
    }
};

static u8* Scenes() {
    void* physics = At<void*>(game_image, PhysicsSystem);
    return physics ? At<u8*>(physics, 8) : nullptr;
}

static void ForEachBody(void* world, const std::function<void(const Body&)>& function) {
    void* scene_of_world = At<void*>(world, PhysicsScene);
    if (scene_of_world == nullptr) {
        scene_of_world = At<void*>(At<void*>(world, 8), 0x117c8);
    }
    u8* scenes = Scenes();
    if (scene_of_world == nullptr || scenes == nullptr) {
        return;
    }
    u8* scene = scenes + At<u32>(scene_of_world, 0xa0) * static_cast<u64>(SceneSize);
    u8* bodies = At<u8*>(scene, SceneBodies);
    const u64 count = At<u64>(scene, SceneBodyCount);
    for (u64 i = 0; i < count; ++i) {
        u8* body = bodies + i * BodySize;
        u8* mesh = At<u32>(body, 8) != ~0u ? At<u8*>(body, BodyMesh) : nullptr;
        if (mesh == nullptr || At<const Vec3*>(body, BodyVertices) == nullptr) {
            continue;
        }
        function({
            .entity = At<u64>(body, BodyEntity),
            .vertices = At<const Vec3*>(body, BodyVertices),
            .num_vertices = At<u64>(mesh, 8),
            .own_vertices = At<const Vec3*>(mesh, 0),
            .triangles = At<const u8*>(mesh, 16),
            .num_triangles = At<u64>(mesh, 24),
        });
    }
}

// ------------------------------------------------------------------------------------------------
// Archives with the objects of all arenas

/// Lets the code of the game take memory from the part for archives.
class ArchiveMemory {
public:
    ArchiveMemory()
        : key{At<u32>(game_image, AllocatorKey)},
          before{GameFunction<void* PS4_SYSV_ABI(u32)>(GetThreadValue)(key)} {
        Set(Allocator());
    }
    ~ArchiveMemory() {
        Set(before);
    }
    static void* Allocator() {
        return *At<void**>(game_image, ArchiveAllocator);
    }

private:
    void Set(void* allocator) {
        GameFunction<s32 PS4_SYSV_ABI(u32, void*)>(SetThreadValue)(key, allocator);
    }
    u32 key;
    void* before;
};

static std::vector<u64> requested;

static void LoadArchive(std::string_view name) {
    ArchiveMemory memory;
    const u64 symbol = GameSymbol(name);
    const s32 error = GameFunction<s32 PS4_SYSV_ABI(void*, u64, void*)>(RequestArchive)(
        At<void*>(game_image, ArchiveLoader), symbol, ArchiveMemory::Allocator());
    if (error != 0) {
        Log() << fmt::format("archive {} can't be loaded: {}", name, error) << std::endl;
        return;
    }
    requested.push_back(symbol);
}

static bool FinishArchives() {
    std::erase_if(requested, [](u64 symbol) {
        ArchiveMemory memory;
        void* archive = nullptr;
        const s32 error = GameFunction<s32 PS4_SYSV_ABI(void*, u64, void**)>(GetArchive)(
            At<void*>(game_image, ArchiveLoader), symbol, &archive);
        return error != 0 || archive;
    });
    return requested.empty();
}

// ------------------------------------------------------------------------------------------------
// The editor

Vec3 Mesh::Anchor() const {
    const Vec3 middle = (low + high) * 0.5f;
    const Vec3 size = high - low;
    const float width = std::max(size[0], size[2]);
    if (std::hypot(middle[0], middle[2]) > width) {
        return {middle[0], low[1], middle[2]};
    }
    // Keeps roots in the ground, but lets things stand that are defined around their middle.
    return {0, low[1] < -0.3f * size[1] ? low[1] : 0, 0};
}

Quat EditorCamera::Rotation() const {
    return AxisRotation({0, 1, 0}, yaw) * AxisRotation({1, 0, 0}, -pitch);
}
Vec3 EditorCamera::Forward() const {
    return Rotate(Rotation(), {0, 0, 1});
}
Vec3 EditorCamera::Right() const {
    return Rotate(Rotation(), {-1, 0, 0});
}
Vec3 EditorCamera::Up() const {
    return Rotate(Rotation(), {0, 1, 0});
}

Editor& GetEditor() {
    static Editor editor;
    return editor;
}

MapObject* Editor::Find(u32 key) {
    const auto it = std::ranges::find(map.objects, key, &MapObject::key);
    return key != 0 && it != map.objects.end() ? &*it : nullptr;
}

void Editor::Remember() {
    undo.push_back(map.objects);
    if (undo.size() > MaxUndo) {
        undo.erase(undo.begin());
    }
    redo.clear();
    dirty = true;
}

void Editor::Undo() {
    if (held && !held_is_new) {
        Drop();
        return;
    }
    if (!undo.empty()) {
        redo.push_back(std::exchange(map.objects, undo.back()));
        undo.pop_back();
        dirty = true;
    }
}

void Editor::Redo() {
    if (!redo.empty()) {
        undo.push_back(std::exchange(map.objects, redo.back()));
        redo.pop_back();
        dirty = true;
    }
}

void Editor::Take(const std::string& asset) {
    Drop();
    Quat rotation{0, 0, 0, 1};
    if (asset.starts_with("goal")) {
        // Looks at the player.
        rotation = AxisRotation({0, 1, 0}, std::round(camera.yaw / 1.5707963f) * 1.5707963f +
                                               3.1415927f);
    }
    const CatalogItem* item = FindItem(asset);
    held = MapObject{
        .asset = asset, .rotation = rotation, .unbreakable = item && item->unbreakable};
    held_is_new = true;
    height = 0;
    std::erase(recent, asset);
    recent.insert(recent.begin(), asset);
    if (recent.size() > 9) {
        recent.pop_back();
    }
}

/// Puts what is held back to where it was.
void Editor::Drop() {
    if (held && !held_is_new && !undo.empty()) {
        map.objects = undo.back();
        undo.pop_back();
    }
    held.reset();
}

void Editor::Say(std::string text) {
    message = std::move(text);
    message_time = 4;
}

const Mesh* Editor::MeshOf(std::string_view asset) const {
    const auto it = meshes.find(GameSymbol(asset));
    return it != meshes.end() ? &it->second : nullptr;
}

/// An object of the map that exists in the match.
struct LiveObject {
    MapObject object;
    std::vector<u64> ids;
    bool has_visual{};
};
static std::map<u32, LiveObject> live;

constexpr const char* BlueNet = "run_netting_a_blue_goal";
constexpr const char* OrangeNet = "run_netting_a_red_goal";
constexpr const char* BlueGlow = "fx_formball_goal_base_blue_rig";
constexpr const char* OrangeGlow = "fx_formball_goal_base_red_rig";
constexpr float FieldGoal = 268; // distance of the goals on the field that they are made for

static void SetDurability(void* world, u64 id, const MapObject& object, const CustomMap& map) {
    void* entity = FindEntity(world, id);
    void* records = entity ? At<void*>(entity, EntityDurabilities) : nullptr;
    const u64 index = entity ? At<u64>(entity, EntityDurability) : ~0ull;
    if (records == nullptr || index == ~0ull) {
        return;
    }
    auto& record = *reinterpret_cast<Durability*>(At<u8*>(records, 8) + index * DurabilitySize);
    if (record.entity != id) {
        return;
    }
    if (object.unbreakable) {
        record.health = record.full_health = 1e12f;
    } else if (map.respawn != 0) {
        record.respawn_delay.fill(static_cast<float>(map.respawn));
        record.lives = 1000000;
    }
}

static LiveObject Create(void* world, const MapObject& object, const CustomMap& map) {
    LiveObject result{.object = object};
    const CatalogItem* item = FindItem(object.asset);
    const auto kind = item ? item->kind : CatalogItem::Object;
    if (kind == CatalogItem::Object) {
        result.ids.push_back(Spawn(world, object.asset, item ? item->type : "actor|npc",
                                   object.position, object.rotation));
        SetDurability(world, result.ids.back(), object, map);
    } else if (kind == CatalogItem::Visual) {
        SpawnVisual(world, object.asset, object.position, object.rotation);
        result.has_visual = true;
    } else if (kind == CatalogItem::Goal) {
        const bool blue = object.asset == "goal_blue";
        const Quat rotation =
            blue ? object.rotation * AxisRotation({0, 1, 0}, 3.1415927f) : object.rotation;
        const Vec3 position =
            object.position - Rotate(rotation, {0, 0, blue ? FieldGoal : -FieldGoal});
        SpawnVisual(world, blue ? BlueNet : OrangeNet, position, rotation);
        result.ids.push_back(
            Spawn(world, blue ? BlueGlow : OrangeGlow, "actor|npc", position, rotation));
        result.has_visual = true;
    }
    return result;
}

/// The players' side of the game gives numbers to its own objects, so look for them.
static std::vector<u64> FindVisuals(void* world, const LiveObject& object) {
    std::vector<u64> ids;
    if (!object.has_visual) {
        return ids;
    }
    MapObject visual = object.object;
    if (visual.asset.starts_with("goal")) {
        const bool blue = visual.asset == "goal_blue";
        visual.asset = blue ? BlueNet : OrangeNet;
        const Quat rotation =
            blue ? visual.rotation * AxisRotation({0, 1, 0}, 3.1415927f) : visual.rotation;
        visual.position =
            visual.position - Rotate(rotation, {0, 0, blue ? FieldGoal : -FieldGoal});
    }
    const u64 symbol = GameSymbol(visual.asset);
    ForEachEntity(world, [&](u64 id, void* entity) {
        if (id >> 63 != 0 && At<u64>(entity, EntityAsset) == symbol &&
            Length(At<Vec3>(entity, EntityPosition) - visual.position) < 0.01f) {
            ids.push_back(id);
        }
    });
    return ids;
}

static void Remove(void* world, const LiveObject& object) {
    for (const u64 id : object.ids) {
        Destroy(world, id);
    }
    for (const u64 id : FindVisuals(world, object)) {
        Destroy(world, id);
    }
}

/// Makes the match look like the map.
static void Synchronize(void* world, const CustomMap& map) {
    std::map<u32, const MapObject*> wanted;
    for (const auto& object : map.objects) {
        wanted[object.key] = &object;
    }
    std::erase_if(live, [&](const auto& entry) {
        const auto it = wanted.find(entry.first);
        if (it != wanted.end() && *it->second == entry.second.object) {
            return false;
        }
        Remove(world, entry.second);
        return true;
    });
    for (const auto& [key, object] : wanted) {
        if (!live.contains(key)) {
            live.emplace(key, Create(world, *object, map));
        }
    }
}

/// Also removes what is left of objects that broke.
static void RemoveAll(void* world) {
    for (const auto& [key, object] : live) {
        Remove(world, object);
    }
    live.clear();
    std::vector<u64> rest;
    ForEachEntity(world, [&](u64 id, void* entity) {
        const char* type = reinterpret_cast<const char*>(static_cast<u8*>(entity) + EntityType);
        if (id >> 63 == 0 && std::string_view{type, strnlen(type, 64)}.contains("|compound")) {
            rest.push_back(id);
        }
    });
    for (const u64 id : rest) {
        Destroy(world, id);
    }
}

static Mesh ReadMesh(const Body& body) {
    Mesh mesh;
    mesh.vertices.assign(body.own_vertices, body.own_vertices + body.num_vertices);
    mesh.low = {1e9f, 1e9f, 1e9f};
    mesh.high = {-1e9f, -1e9f, -1e9f};
    for (const auto& vertex : mesh.vertices) {
        for (u32 i = 0; i < 3; ++i) {
            mesh.low[i] = std::min(mesh.low[i], vertex[i]);
            mesh.high[i] = std::max(mesh.high[i], vertex[i]);
        }
    }
    std::map<std::pair<u32, u32>, Vec3> normals;
    std::set<std::pair<u32, u32>> edges;
    for (u64 i = 0; i < body.num_triangles; ++i) {
        const auto triangle = body.Triangle(i);
        if (std::ranges::any_of(triangle, [&](u32 v) { return v >= body.num_vertices; })) {
            continue;
        }
        mesh.triangles.push_back(triangle);
        const Vec3& a = mesh.vertices[triangle[0]];
        const Vec3 normal = Normalize(
            Cross(mesh.vertices[triangle[1]] - a, mesh.vertices[triangle[2]] - a));
        for (u32 k = 0; k < 3; ++k) {
            const auto edge = std::minmax(triangle[k], triangle[(k + 1) % 3]);
            const auto [it, is_new] = normals.emplace(edge, normal);
            if (is_new) {
                edges.insert(edge);
            } else if (Dot(it->second, normal) > 0.9f) {
                edges.erase(edge); // nearly flat here
            }
        }
    }
    for (const auto& [a, b] : edges) {
        mesh.edges.push_back({a, b});
    }
    return mesh;
}

/// Remembers the shapes of all objects that are in the match.
static void CollectMeshes(void* world, Editor& editor) {
    std::map<u64, u64> missing;
    ForEachEntity(world, [&](u64 id, void* entity) {
        const u64 asset = At<u64>(entity, EntityAsset);
        if (id != 0 && !editor.meshes.contains(asset)) {
            missing.emplace(id, asset);
        }
    });
    if (missing.empty()) {
        return;
    }
    ForEachBody(world, [&](const Body& body) {
        const auto it = missing.find(body.entity);
        if (it != missing.end() && body.num_vertices > 3 && body.num_vertices < 20000) {
            editor.meshes.emplace(it->second, ReadMesh(body));
        }
    });
}

/// Creates each kind of object once far away, to learn its shape.
static void SampleShapes(void* world, Editor& editor) {
    struct Sample {
        const CatalogItem* item;
        u64 id;
    };
    static std::vector<Sample> samples;
    static std::set<const CatalogItem*> tried;
    static u32 frames = 0;
    constexpr u32 Patience = 60; // the shape of loose objects comes later
    if (++frames < Patience && std::ranges::any_of(samples, [&](const Sample& sample) {
            return !editor.MeshOf(sample.item->asset);
        })) {
        return;
    }
    frames = 0;
    for (const auto& sample : std::exchange(samples, {})) {
        Destroy(world, sample.id);
    }
    editor.loading = 0;
    for (const auto& item : Catalog()) {
        if (item.kind != CatalogItem::Object || tried.contains(&item) ||
            editor.MeshOf(item.asset)) {
            continue;
        }
        if (samples.size() < 6) {
            tried.insert(&item);
            const float x = 60.0f * static_cast<float>(samples.size());
            samples.push_back(
                {&item, Spawn(world, item.asset, item.type, {900 + x, 700, 900}, {0, 0, 0, 1})});
        } else {
            ++editor.loading;
        }
    }
}

struct Hit {
    float distance = 1e9f;
    Vec3 normal{0, 1, 0};
    u64 entity{};
};

/// Follows a line of sight to the first surface.
static Hit Look(void* world, const Vec3& from, const Vec3& direction,
                const std::function<bool(u64)>& counts) {
    Hit hit;
    ForEachBody(world, [&](const Body& body) {
        if (!counts(body.entity)) {
            return;
        }
        for (u64 i = 0; i < body.num_triangles; ++i) {
            const auto t = body.Triangle(i);
            if (t[0] >= body.num_vertices || t[1] >= body.num_vertices ||
                t[2] >= body.num_vertices) {
                continue;
            }
            const Vec3 a = body.vertices[t[0]];
            const Vec3 ab = body.vertices[t[1]] - a;
            const Vec3 ac = body.vertices[t[2]] - a;
            const Vec3 p = Cross(direction, ac);
            const float d = Dot(ab, p);
            if (std::abs(d) < 1e-6f) {
                continue;
            }
            const Vec3 s = from - a;
            const float u = Dot(s, p) / d;
            const Vec3 q = Cross(s, ab);
            const float v = Dot(direction, q) / d;
            const float distance = Dot(ac, q) / d;
            if (u >= 0 && v >= 0 && u + v <= 1 && distance > 0.1f && distance < hit.distance) {
                const Vec3 normal = Normalize(Cross(ab, ac));
                hit = {distance, Dot(normal, direction) > 0 ? normal * -1.0f : normal,
                       body.entity};
            }
        }
    });
    return hit;
}

/// Distance to a box, or nothing.
static std::optional<float> LookAtBox(const Vec3& from, const Vec3& direction,
                                      const MapObject& object, const Vec3& low, const Vec3& high) {
    const Quat back = Inverse(object.rotation);
    const Vec3 o = Rotate(back, from - object.position);
    const Vec3 d = Rotate(back, direction);
    float near = 0, far = 1e9f;
    for (u32 i = 0; i < 3; ++i) {
        const float a = (low[i] - o[i]) / d[i];
        const float b = (high[i] - o[i]) / d[i];
        near = std::max(near, std::min(a, b));
        far = std::min(far, std::max(a, b));
    }
    return near <= far && near > 0 ? std::optional{near} : std::nullopt;
}

static void MoveCamera(Editor& editor, float seconds, const EditorInput& input) {
    auto& camera = editor.camera;
    if (editor.menu) {
        return;
    }
    constexpr float Pi = 3.1415927f;
    camera.yaw = std::remainder(camera.yaw - input.x * 0.0022f, 2 * Pi);
    camera.pitch = std::clamp(camera.pitch - input.y * 0.0022f, -1.55f, 1.55f);

    const bool* keys = SDL_GetKeyboardState(nullptr);
    const auto axis = [keys](SDL_Scancode more, SDL_Scancode less) {
        return static_cast<float>(keys[more]) - static_cast<float>(keys[less]);
    };
    if (keys[SDL_SCANCODE_LCTRL]) {
        return; // for shortcuts
    }
    const Vec3 way = camera.Forward() * axis(SDL_SCANCODE_W, SDL_SCANCODE_S) +
                     camera.Right() * axis(SDL_SCANCODE_D, SDL_SCANCODE_A) +
                     Vec3{0, axis(SDL_SCANCODE_SPACE, SDL_SCANCODE_X), 0};
    const float speed = keys[SDL_SCANCODE_LSHIFT] ? 220.0f : 70.0f;
    camera.position = camera.position + Normalize(way) * (speed * seconds);
    for (float& value : camera.position) {
        value = std::clamp(value, -1500.0f, 1500.0f);
    }
}

static void Edit(void* world, float seconds, Editor& editor) {
    const EditorInput input = std::exchange(editor.input, {});
    MoveCamera(editor, seconds, input);

    // What is under the crosshair?
    std::map<u64, u32> keys;
    for (const auto& [key, object] : live) {
        for (const u64 id : object.ids) {
            keys[id] = key;
        }
        for (const u64 id : FindVisuals(world, object)) {
            keys[id] = key;
        }
    }
    const Vec3 from = editor.camera.position;
    const Vec3 direction = editor.camera.Forward();
    const Hit hit = Look(world, from, direction,
                         [&](u64 entity) { return entity == 0 || keys.contains(entity); });
    editor.pointed = 0;
    if (!editor.held && !editor.menu) {
        float nearest = hit.distance;
        if (hit.entity != 0) {
            editor.pointed = keys[hit.entity];
        }
        for (const auto& object : editor.map.objects) {
            const CatalogItem* item = FindItem(object.asset);
            if (item == nullptr ||
                (item->kind != CatalogItem::Goal && item->kind != CatalogItem::Marker)) {
                continue;
            }
            const Vec3 size = item->kind == CatalogItem::Goal ? GoalSize : Vec3{8, 8, 8};
            const auto distance =
                LookAtBox(from, direction, object, {-size[0] / 2, 0, -size[2] / 2},
                          {size[0] / 2, size[1], size[2] / 2});
            if (distance && *distance < nearest) {
                nearest = *distance;
                editor.pointed = object.key;
            }
        }
    }

    const bool* down = SDL_GetKeyboardState(nullptr);
    const bool control = down[SDL_SCANCODE_LCTRL];
    if (editor.held) {
        auto& held = *editor.held;
        const float turns = input.wheel;
        if (turns != 0) {
            if (control) {
                editor.height += turns * (editor.snap ? editor.grid : 1.0f);
            } else if (down[SDL_SCANCODE_LALT]) {
                editor.distance = std::clamp(editor.distance + turns * 5, 10.0f, 500.0f);
            } else {
                constexpr float Step = 0.2617994f; // 15 degrees
                Vec3 axis{0, 1, 0};
                if (down[SDL_SCANCODE_LSHIFT] || down[SDL_SCANCODE_Z]) {
                    // Around the axis that points most to the side, or to the player.
                    const Vec3 way =
                        down[SDL_SCANCODE_Z] ? direction : editor.camera.Right();
                    axis = std::abs(way[0]) > std::abs(way[2])
                               ? Vec3{std::copysign(1.0f, way[0]), 0, 0}
                               : Vec3{0, 0, std::copysign(1.0f, way[2])};
                }
                held.rotation = AxisRotation(axis, turns * Step) * held.rotation;
            }
        }
        const Mesh* mesh = editor.MeshOf(held.asset);
        const Vec3 anchor = mesh ? mesh->Anchor() : Vec3{};
        const bool on_ground = !editor.floating && hit.distance < 1000;
        Vec3 target = from + direction * (on_ground ? hit.distance : editor.distance);
        if (editor.snap) {
            const auto snap = [&](float& v) { v = std::round(v / editor.grid) * editor.grid; };
            snap(target[0]);
            snap(target[2]);
            if (!on_ground) {
                snap(target[1]);
            } else if (hit.normal[1] > 0.3f) {
                // The ground may have another height there.
                const Hit ground = Look(world, {target[0], target[1] + 12, target[2]}, {0, -1, 0},
                                        [&](u64 id) { return id == 0 || keys.contains(id); });
                if (ground.distance < 40) {
                    target[1] += 12 - ground.distance;
                }
            }
        }
        target[1] += editor.height;
        if (mesh && Length(Vec3{held.rotation[0], 0, held.rotation[2]}) > 0.01f) {
            // Tilted, so another part is the lowest one.
            float lowest = 1e9f;
            for (const auto& vertex : mesh->vertices) {
                lowest = std::min(lowest, Rotate(held.rotation, vertex - anchor)[1]);
            }
            target[1] -= lowest;
        }
        held.position = target - Rotate(held.rotation, anchor);
    }

    if (input.left && !editor.menu) {
        if (editor.held) {
            if (editor.map.objects.size() >= MaxObjects) {
                editor.Say("This map is full");
            } else {
                if (editor.held_is_new) {
                    editor.Remember();
                }
                MapObject object = *editor.held;
                object.key = editor.next_key++;
                editor.map.objects.push_back(object);
                editor.dirty = true;
                if (!editor.held_is_new) {
                    editor.held.reset();
                }
            }
        } else if (const MapObject* object = editor.Find(editor.pointed)) {
            const MapObject taken = *object;
            editor.Remember();
            std::erase_if(editor.map.objects,
                          [&](const MapObject& o) { return o.key == taken.key; });
            editor.held = taken;
            editor.held_is_new = false;
            editor.height = 0;
        }
    }
    if (input.right && !editor.menu) {
        editor.Drop();
    }
    if (input.middle && !editor.menu) {
        editor.floating = !editor.floating;
    }
    for (const u32 key : input.keys) {
        if (control) {
            if (key == SDL_SCANCODE_Z) {
                editor.Undo();
            } else if (key == SDL_SCANCODE_Y) {
                editor.Redo();
            } else if (key == SDL_SCANCODE_S) {
                editor.Say(SaveMap(editor.map) ? "Saved" : "The map can't be saved");
                editor.dirty = false;
            }
        } else if (key == SDL_SCANCODE_C) {
            if (const MapObject* object = editor.Find(editor.pointed)) {
                const MapObject copy = *object;
                editor.Take(copy.asset);
                editor.held->rotation = copy.rotation;
                editor.held->unbreakable = copy.unbreakable;
            }
        } else if (key == SDL_SCANCODE_DELETE || key == SDL_SCANCODE_BACKSPACE ||
                   key == SDL_SCANCODE_R) {
            if (editor.held) {
                // The state before it was taken is already remembered.
                editor.held.reset();
                editor.dirty = true;
            } else if (editor.Find(editor.pointed)) {
                editor.Remember();
                std::erase_if(editor.map.objects, [&](const MapObject& o) {
                    return o.key == editor.pointed;
                });
            }
        } else if (key == SDL_SCANCODE_B) {
            if (editor.held) {
                editor.held->unbreakable = !editor.held->unbreakable;
            } else if (editor.Find(editor.pointed)) {
                editor.Remember();
                auto& object = *editor.Find(editor.pointed);
                object.unbreakable = !object.unbreakable;
            }
        } else if (key == SDL_SCANCODE_G) {
            editor.snap = !editor.snap;
        } else if (key == SDL_SCANCODE_F) {
            editor.floating = !editor.floating;
        } else if (key >= SDL_SCANCODE_1 && key <= SDL_SCANCODE_9) {
            const u32 index = key - SDL_SCANCODE_1;
            if (index < editor.recent.size()) {
                const std::string asset = editor.recent[index];
                const auto order = editor.recent;
                editor.Take(asset);
                editor.recent = order; // the numbers stay
            }
        }
    }
}

// ------------------------------------------------------------------------------------------------
// Matches on own maps

static std::string wanted_match;
static u64 wanted_platform;
static u64 wanted_type;
static bool applied;          // The objects of the map are there.
static u32 frames_in_menu;
static std::atomic<bool> session_runs;
static std::vector<MapObject> originals; // objects of the arena itself

static void StartSession(Session session, CustomMap map) {
    auto& editor = GetEditor();
    std::scoped_lock lock{editor.mutex};
    for (auto& object : map.objects) {
        object.key = editor.next_key++;
    }
    const bool alone = session == Session::Edit;
    wanted_match = fmt::format(R"({{
        "ownername": "", "script": "", "findplatform": -1, "platform": -1, "findgametype": -1,
        "no_lobby": {0}, "no_secondary": {0}, "no_chooser": {0}, "no_rounds": {0},
        "no_tribs": {1}, "no_powers": {1}, "servers": {{ "region": "" }},
        "options": {{ "disasters": {2}, "closedlobby": true }},
        "develop": {{ "dmode": false, "cloud": false }},
        "dummies": [], "classes": [2],
        "loadout": [{{ "derived_from": ["alienforms", "alien_blob_form"] }}]
    }})",
                               alone, alone || !map.drops, !alone && map.disasters);
    wanted_platform = GameSymbol(map.platform);
    wanted_type = GameSymbol(map.mode);
    editor.session = session;
    editor.map = std::move(map);
    editor.ready = editor.testing = editor.menu = editor.browser = false;
    editor.dirty = editor.rebuild = editor.leave = false;
    editor.held.reset();
    editor.undo.clear();
    editor.redo.clear();
    editor.camera = {};
    editor.input = {};
    applied = false;
    frames_in_menu = 0;
    session_runs = true;
    live.clear();
    originals.clear();
}

void EditMap(CustomMap map) {
    StartSession(Session::Edit, std::move(map));
}

void PlayMap(CustomMap map) {
    StartSession(Session::Play, std::move(map));
}

bool CanOpenMap() {
    return game_image && At<void*>(game_image, HostGame) == nullptr;
}

static void RunTestCommands(void* world);

void UpdateCreatorClient(void* client) {
    std::string match;
    bool leave = false;
    {
        auto& editor = GetEditor();
        std::scoped_lock lock{editor.mutex};
        match = std::exchange(wanted_match, {});
        leave = std::exchange(editor.leave, false);
        if (leave) {
            editor.Drop();
            editor.dirty = !SaveMap(editor.map);
        }
        if (!match.empty() || At<void*>(game_image, HostGame)) {
            frames_in_menu = 0;
        } else if (editor.session != Session::None && ++frames_in_menu > 600) {
            // Back in the menu
            editor.Drop();
            if (editor.dirty) {
                SaveMap(editor.map);
            }
            editor.session = Session::None;
            editor.ready = false;
            session_runs = false;
        }
    }
    if (!match.empty()) {
        OpenMatch(game_image, client, match, wanted_platform, wanted_type);
    }
    if (void* host = At<void*>(game_image, HostGame); host && leave) {
        // The same as when the host leaves with the menu of the game.
        GameFunction<void PS4_SYSV_ABI(void*, void*)>(EndMatch)(host, game_image + OwnPeer);
    }
    if (!At<void*>(game_image, HostGame)) {
        RunTestCommands(nullptr);
    }
}

/// Gets the objects of the arena while the game creates them.
static void PS4_SYSV_ABI OnPlaceEntity(void* world, Placement* place) {
    if (!session_runs) {
        GameFunction<void PS4_SYSV_ABI(void*, Placement*)>(PlaceEntity)(world, place);
        return;
    }
    auto& editor = GetEditor();
    std::scoped_lock lock{editor.mutex};
    originals.push_back({.asset = NameOf(world, place->asset),
                         .position = place->position,
                         .rotation = place->rotation});
}

/// Uses the objects of the arena for a new map.
static void AdoptOriginals(Editor& editor) {
    for (MapObject object : originals) {
        if (object.asset.empty()) {
            continue;
        }
        if (editor.map.platform == "run_platform_formball") {
            // Own goals take the place of these.
            const bool blue = object.asset == BlueNet;
            if (blue || object.asset == OrangeNet) {
                object = {.asset = blue ? "goal_blue" : "goal_orange",
                          .position = {0, 0, blue ? FieldGoal : -FieldGoal},
                          .rotation = blue ? AxisRotation({0, 1, 0}, 3.1415927f)
                                           : Quat{0, 0, 0, 1}};
            } else if (object.asset == BlueGlow || object.asset == OrangeGlow) {
                continue;
            }
        }
        object.key = editor.next_key++;
        editor.map.objects.push_back(object);
    }
    editor.dirty = true;
}

/// Tells the game that the ball is in a goal, which it only expects at the places of its own.
static void Score(void* world, u32 team) {
    // The game finds the goal by its number. This number leads to our memory instead of its own.
    static u8* fake = new u8[2 * SceneSize]{};
    static std::array<u8, TriggerSize> trigger{};
    u8* scenes = Scenes();
    const s64 distance = fake + SceneSize - scenes;
    const s64 index = distance / SceneSize;
    if (distance < 0 || index >= 0xffffffff) {
        Log() << "no place for a goal" << std::endl;
        return;
    }
    u8* scene = scenes + index * SceneSize;
    At<u8*>(scene, SceneTriggers) = trigger.data();
    At<u64>(scene, SceneTriggerCount) = 1;
    At<u32>(trigger.data(), 0x10) = 1;
    At<u64>(trigger.data(), 0x40) = GameSymbol(fmt::format("goal{}", team + 1));

    std::array<u32, 16> event{};
    event[2] = 0;                       // number of the goal
    event[3] = static_cast<u32>(index); // where it is
    event[4] = 1;                       // which use of the number
    // Of what touched the goal, only its match matters.
    std::array<void*, 0x20> owner{};
    owner[0x78 / sizeof(void*)] = world;
    void* object = owner.data();
    GameFunction<u64 PS4_SYSV_ABI(void*, void*)>(OnGoal)(&object, event.data());
}

static u64 PS4_SYSV_ABI OnGameGoal(void* object, void* event) {
    // The goals of an own map are elsewhere.
    return session_runs ? 0 : GameFunction<u64 PS4_SYSV_ABI(void*, void*)>(OnGoal)(object, event);
}

static void WatchGoals(void* world, const CustomMap& map) {
    const u64 ball = At<u64>(world, MatchBall);
    if (ball == ~0ull || At<u64>(world, MatchPlatform + 8) != GameSymbol("form_ball")) {
        return;
    }
    std::optional<Vec3> middle;
    ForEachBody(world, [&](const Body& body) {
        if (body.entity == ball && body.num_vertices > 0 && !middle) {
            Vec3 sum{};
            for (u64 i = 0; i < body.num_vertices; ++i) {
                sum = sum + body.vertices[i];
            }
            middle = sum * (1.0f / static_cast<float>(body.num_vertices));
        }
    });
    if (!middle) {
        return;
    }
    for (const auto& object : map.objects) {
        if (!object.asset.starts_with("goal_")) {
            continue;
        }
        const Vec3 p = Rotate(Inverse(object.rotation), *middle - object.position);
        if (std::abs(p[0]) < GoalSize[0] / 2 && p[1] > -2 && p[1] < GoalSize[1] &&
            std::abs(p[2]) < GoalSize[2] / 2) {
            Log() << fmt::format("goal: {}", object.asset) << std::endl;
            Score(world, object.asset == "goal_blue" ? 0 : 1);
            return;
        }
    }
}

static u32 PS4_SYSV_ABI OnFindStart(void* world, u64 team, float* radius, float* position) {
    const u32 result = GameFunction<u32 PS4_SYSV_ABI(void*, u64, float*, float*)>(FindStart)(
        world, team, radius, position);
    if (!session_runs) {
        return result;
    }
    auto& editor = GetEditor();
    std::scoped_lock lock{editor.mutex};
    const bool teams = editor.map.mode != "deathmatch";
    std::vector<const MapObject*> starts;
    for (const auto& object : editor.map.objects) {
        if (teams && object.asset == (team == 0 ? "start_blue" : "start_orange")) {
            starts.push_back(&object);
        }
    }
    if (starts.empty()) {
        for (const auto& object : editor.map.objects) {
            if (object.asset == "start") {
                starts.push_back(&object);
            }
        }
    }
    if (starts.empty()) {
        return result;
    }
    const Vec3 start = starts[team % starts.size()]->position;
    const float height = position[1]; // they fall from the sky
    position[0] = start[0];
    position[1] = start[1] + height;
    position[2] = start[2];
    *radius = teams ? 8.0f : 3.0f;
    return 1;
}

static u64 PS4_SYSV_ABI OnSpawnBall(void* world, const char* name, u64 asset, const char* type,
                                    const float* position, const float* rotation,
                                    const float* velocity, const float* spin, s32 a, s32 b, s32 c,
                                    s64 d, s32 e, s32 f) {
    Vec3 own_position;
    const Vec3 rest{};
    if (session_runs) {
        auto& editor = GetEditor();
        std::scoped_lock lock{editor.mutex};
        std::vector<const MapObject*> starts;
        for (const auto& object : editor.map.objects) {
            if (object.asset == "ball") {
                starts.push_back(&object);
            }
        }
        if (!starts.empty()) {
            static u32 turn = 0;
            own_position = starts[turn++ % starts.size()]->position + Vec3{0, 8, 0};
            position = own_position.data();
            velocity = spin = rest.data();
        }
    }
    return GameFunction<u64 PS4_SYSV_ABI(void*, const char*, u64, const char*, const float*,
                                         const float*, const float*, const float*, s32, s32, s32,
                                         s64, s32, s32)>(SpawnEntity)(
        world, name, asset, type, position, rotation, velocity, spin, a, b, c, d, e, f);
}

static void UpdateSession(void* world, float seconds) {
    auto& editor = GetEditor();
    std::scoped_lock lock{editor.mutex};
    const s32 state = At<s32>(world, MatchState);
    static void* last_world = nullptr;
    static s32 last_state = -1;
    if (world != last_world) {
        for (const char* archive : Archives) {
            LoadArchive(archive);
        }
        if (editor.map.mode == "form_ball" || editor.map.HasGoals()) {
            LoadArchive("run_platform_formball");
        }
    }
    if (world != last_world || state != last_state) {
        Log() << fmt::format("world {} state {} platform {:016x} originals {} live {}",
                             fmt::ptr(world), state, At<u64>(world, MatchPlatform),
                             originals.size(), live.size())
              << std::endl;
        if (state == StateLoading) {
            // The game starts with an empty arena for each round.
            applied = false;
            live.clear();
        }
        last_world = world;
        last_state = state;
    }
    const bool loaded = FinishArchives();
    if (state <= StateLoading || At<u64>(world, MatchPlatform) != GameSymbol(editor.map.platform)) {
        return;
    }
    if (!applied) {
        if (!loaded) {
            return;
        }
        if (editor.session == Session::Edit && editor.map.objects.empty() && editor.undo.empty()) {
            AdoptOriginals(editor);
        }
        originals.clear();
        Synchronize(world, editor.map);
        applied = true;
        editor.ready = true;
    }
    if (editor.session == Session::Play) {
        if (state == StateRunning) {
            WatchGoals(world, editor.map);
        }
        return;
    }

    editor.message_time -= seconds;
    if (std::exchange(editor.rebuild, false)) {
        RemoveAll(world);
        Synchronize(world, editor.map);
        if (const u64 ball = At<u64>(world, MatchBall); ball != ~0ull) {
            Destroy(world, ball);
            At<u64>(world, MatchBall) = ~0ull;
            At<float>(world, BallDelay) = 0.5f;
        }
    }
    if (editor.testing) {
        if (editor.dirty) {
            editor.dirty = !SaveMap(editor.map);
        }
        WatchGoals(world, editor.map);
        return;
    }
    Edit(world, seconds, editor);
    Synchronize(world, editor.map);
    CollectMeshes(world, editor);
    SampleShapes(world, editor);
    editor.since_save += seconds;
    if (editor.dirty && editor.since_save > 3 && (!editor.held || editor.held_is_new)) {
        SaveMap(editor.map);
        editor.dirty = false;
        editor.since_save = 0;
    }
}

static void PS4_SYSV_ABI OnUpdateMatch(float seconds, void* world) {
    GameFunction<void PS4_SYSV_ABI(float, void*)>(UpdateMatch)(seconds, world);
    if (session_runs) {
        UpdateSession(world, seconds);
    }
    RunTestCommands(world);
}

static void PS4_SYSV_ABI OnShowView(void* view, u64 index) {
    if (session_runs && index == 0) {
        auto& editor = GetEditor();
        std::scoped_lock lock{editor.mutex};
        if (editor.session == Session::Edit && editor.ready && !editor.testing) {
            const auto rotation = editor.camera.Rotation();
            void** functions = At<void**>(view, 0);
            using Set = void PS4_SYSV_ABI(void*, const float*);
            reinterpret_cast<Set*>(functions[0x70 / 8])(view, editor.camera.position.data());
            reinterpret_cast<Set*>(functions[0x78 / 8])(view, rotation.data());
            editor.camera.fov = At<float>(view, 0x98);
        }
    }
    GameFunction<void PS4_SYSV_ABI(void*, u64)>(ShowView)(view, index);
}

static void PS4_SYSV_ABI OnDrawHud(void* view) {
    if (session_runs) {
        auto& editor = GetEditor();
        std::scoped_lock lock{editor.mutex};
        if (editor.session == Session::Edit && editor.ready && !editor.testing) {
            return;
        }
    }
    GameFunction<void PS4_SYSV_ABI(void*)>(DrawHud)(view);
}

// ------------------------------------------------------------------------------------------------
// Keyboard and mouse

bool CreatorTakesInput() {
    auto& editor = GetEditor();
    std::scoped_lock lock{editor.mutex};
    return editor.TakesInput();
}

bool CreatorLooksAround() {
    auto& editor = GetEditor();
    std::scoped_lock lock{editor.mutex};
    return editor.TakesInput() && !editor.browser && !editor.menu;
}

bool ProcessCreatorEvent(SDL_Window* window, SDL_Event& event) {
    if (event.type < SDL_EVENT_KEY_DOWN || event.type > SDL_EVENT_MOUSE_WHEEL) {
        return false;
    }
    const bool key_down = event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat;
    const auto key = event.key.scancode;
    auto& editor = GetEditor();
    std::unique_lock lock{editor.mutex};
    if (key_down && key == SDL_SCANCODE_F6 && editor.session == Session::None && CanOpenMap()) {
        editor.browser = !editor.browser;
        return true;
    }
    if (key_down && key == SDL_SCANCODE_F5 && editor.session == Session::Edit && editor.ready) {
        editor.Drop();
        editor.testing = !editor.testing;
        editor.menu = false;
        // Repairs what broke.
        editor.rebuild = true;
        return true;
    }
    if (!editor.TakesInput()) {
        return false;
    }
    const bool is_key = event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP;
    if (is_key && key >= SDL_SCANCODE_F7 && key <= SDL_SCANCODE_F12) {
        return false; // for pictures and tests
    }
    const bool typing = ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput;
    if (key_down && !typing && (key == SDL_SCANCODE_TAB || key == SDL_SCANCODE_ESCAPE)) {
        if (editor.browser) {
            editor.browser = key != SDL_SCANCODE_ESCAPE;
        } else {
            editor.menu = !editor.menu;
        }
        return true;
    }
    if (editor.browser || editor.menu) {
        lock.unlock();
        ImGui::Core::ProcessEvent(&event);
        return true;
    }
    switch (event.type) {
    case SDL_EVENT_MOUSE_MOTION:
        editor.input.x += event.motion.xrel;
        editor.input.y += event.motion.yrel;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        // The system may exchange the directions while Shift is down.
        editor.input.wheel += event.wheel.y != 0 ? event.wheel.y : event.wheel.x;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        editor.input.left |= event.button.button == SDL_BUTTON_LEFT;
        editor.input.right |= event.button.button == SDL_BUTTON_RIGHT;
        editor.input.middle |= event.button.button == SDL_BUTTON_MIDDLE;
        break;
    case SDL_EVENT_KEY_DOWN:
        if (key_down) {
            editor.input.keys.push_back(key);
        }
        break;
    default:
        break;
    }
    return true;
}

// ------------------------------------------------------------------------------------------------
// Commands of test scripts

static void RunCommand(void* world, const std::string& line) {
    std::istringstream in{line};
    std::string command;
    in >> command;
    auto& editor = GetEditor();
    if (command == "edit") {
        // edit ARENA MODE NAME
        CustomMap map;
        in >> map.platform >> map.mode >> map.name;
        if (const auto saved = LoadMap(map.name)) {
            map = *saved;
        }
        EditMap(std::move(map));
    } else if (command == "play") {
        std::string name;
        in >> name;
        if (auto map = LoadMap(name)) {
            PlayMap(std::move(*map));
        } else {
            Log() << "no such map" << std::endl;
        }
    } else if (command == "cam") {
        std::scoped_lock lock{editor.mutex};
        auto& c = editor.camera;
        in >> c.position[0] >> c.position[1] >> c.position[2] >> c.yaw >> c.pitch;
        c.yaw *= 0.0174533f;
        c.pitch *= 0.0174533f;
    } else if (command == "add") {
        std::scoped_lock lock{editor.mutex};
        MapObject object;
        float yaw{};
        in >> object.asset >> object.position[0] >> object.position[1] >> object.position[2] >>
            yaw;
        object.rotation = AxisRotation({0, 1, 0}, yaw * 0.0174533f);
        object.key = editor.next_key++;
        editor.Remember();
        editor.map.objects.push_back(object);
    } else if (command == "leave") {
        std::scoped_lock lock{editor.mutex};
        editor.leave = true;
    } else if (command == "take") {
        std::scoped_lock lock{editor.mutex};
        std::string asset;
        in >> asset;
        editor.Take(asset);
    } else if (command == "state") {
        std::scoped_lock lock{editor.mutex};
        Log() << fmt::format("objects {} live {} pointed {} held {} undo {} meshes {} loading {} "
                             "camera {:.1f} {:.1f} {:.1f} fov {:.3f}",
                             editor.map.objects.size(), live.size(), editor.pointed,
                             editor.held ? editor.held->asset : "-", editor.undo.size(),
                             editor.meshes.size(), editor.loading, editor.camera.position[0],
                             editor.camera.position[1], editor.camera.position[2],
                             editor.camera.fov)
              << std::endl;
        for (const auto& item : Catalog()) {
            if (item.kind == CatalogItem::Object && !editor.MeshOf(item.asset)) {
                Log() << "no shape: " << item.asset << std::endl;
            }
        }
    }
}

static void RunTestCommands(void* world) {
    if (!Settings().test_mouse) {
        return;
    }
    static u32 frame = 0;
    if (++frame % 10 != 0) {
        return;
    }
    const auto path = Common::FS::GetUserPath(Common::FS::PathType::UserDir) / "creator_test.txt";
    std::error_code error;
    if (!std::filesystem::exists(path, error)) {
        return;
    }
    std::vector<std::string> lines;
    {
        std::ifstream file{path};
        std::string line;
        while (std::getline(file, line)) {
            lines.push_back(line);
        }
    }
    if (lines.empty() || lines.back() != "end") {
        return;
    }
    std::filesystem::remove(path, error);
    lines.pop_back();
    for (const auto& line : lines) {
        RunCommand(world, line);
    }
}

// ------------------------------------------------------------------------------------------------

/// Lets our function take the place of one that is called here, or jumped to at the end.
static void Intercept(u8* image, u32 call, u32 before, u32 stub, void* target) {
    u32 distance;
    std::memcpy(&distance, image + call + 1, sizeof(distance));
    const u8 opcode = image[call];
    ASSERT((opcode == 0xe8 || opcode == 0xe9) && call + 5 + distance == before);
    ReplaceByCall(image, call, 5, stub, target);
    image[call] = opcode;
}

void ConnectCreator(u8* image) {
    game_image = image;
    Log() << fmt::format("image {}", fmt::ptr(image)) << std::endl;
    for (u32 i = 0; i < UpdateMatchCalls.size(); ++i) {
        Intercept(image, UpdateMatchCalls[i], UpdateMatch, 13 + i,
                  reinterpret_cast<void*>(&OnUpdateMatch));
    }
    for (u32 i = 0; i < ShowViewCalls.size(); ++i) {
        Intercept(image, ShowViewCalls[i], ShowView, 16 + i,
                  reinterpret_cast<void*>(&OnShowView));
    }
    for (u32 i = 0; i < PlaceEntityCalls.size(); ++i) {
        Intercept(image, PlaceEntityCalls[i], PlaceEntity, 18 + i,
                  reinterpret_cast<void*>(&OnPlaceEntity));
    }
    for (u32 i = 0; i < FindStartCalls.size(); ++i) {
        Intercept(image, FindStartCalls[i], FindStart, 20 + i,
                  reinterpret_cast<void*>(&OnFindStart));
    }
    Intercept(image, DrawHudCall, DrawHud, 24, reinterpret_cast<void*>(&OnDrawHud));
    Intercept(image, SpawnBallCall, SpawnEntity, 22, reinterpret_cast<void*>(&OnSpawnBall));

    // Here the game only takes the address of a function. Let it take the one of our stub.
    constexpr u32 GoalStub = 23;
    std::array<u8, 7> use;
    std::memcpy(use.data(), image + GoalHandlerUse, use.size());
    ReplaceByCall(image, GoalHandlerUse, 5, GoalStub, reinterpret_cast<void*>(&OnGameGoal));
    const u32 distance = FreeCode + GoalStub * StubSize - (GoalHandlerUse + 7);
    std::memcpy(use.data() + 3, &distance, sizeof(distance));
    std::memcpy(image + GoalHandlerUse, use.data(), use.size());
}

} // namespace Deformers
