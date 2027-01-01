// ===========================================================================
// The reference-counted resource table behind rmp::Texture and friends.
//
// One slot per loaded resource. The count lives on the slot, not on the handle,
// which is what makes two handles to the same name share one GPU object rather
// than load it twice.
//
// =============================================================================
// CRITICAL -- OPTIMISED CODE, READ src/rmp/CLAUDE.md ("Named resources and
// animation tags") BEFORE CHANGING THE TABLE: its name index holds
// std::string_views INTO the slots. A slot that moves, or a name released
// before let_go() takes its entry out, leaves the index pointing at freed memory.
// =============================================================================
// What is in a slot is a heap block of its own, so it never moves while the
// table grows.
//
// EACH SLOT OWNS ITS PAYLOAD through a std::shared_ptr<void>, which carries the
// payload type's destructor with it: the table never learns what a SheetData
// is, and the sheet's tables are freed by the language when the slot lets go.
// The raylib Unload* is the table's job and happens first. It used to be a
// 64-byte byte array memcpy'd from the caller, at offset 109 of a struct with
// alignof 4, read back through reinterpret_cast -- undefined behaviour on every
// access, and a type with a vector in it could not have lived there at all.
//
// A HANDLE IS A KEY, NOT AN ADDRESS (slots.h). One that outlives release_all()
// -- a global rmp::Texture, say -- finds nothing from then on, whatever has been
// loaded into its place since, so its destructor counts down nobody. It was the
// slot's address: the next load reused the slot, and the old handle read the new
// resource and unloaded it while the one that loaded it still held it.
// tests/property/assets_prop.cpp found it, playing handles against a model.
//
// The seam for tests: a resource is loaded through the function pointers in
// assets.cpp, so a headless test can install one that fabricates payloads and
// never touches the GPU. That is what makes the counting testable without a
// window.
// ===========================================================================

#include <rmp/assets.h>

#include "../internal.h"
#include "slots.h"

#include <raylib.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rmp::detail {

namespace {

// WARNING: borrows the sheet's tag names; it lives exactly as long as they do.
using TagIndex = std::unordered_map<std::string_view, int>;

struct SlotData {
    std::unique_ptr<TagIndex> tags;
    // The WHOLE name, compared whole. It used to be a 96-byte buffer compared
    // with strncmp, so two names sharing a 95-character prefix were one cache
    // entry and the second load handed back the first texture.
    std::string name;
    ResourceKind kind{};
    int font_size = 0;
    int refs = 0;
    bool named = false; // false = adopted, never matched by name
    std::shared_ptr<void> payload;
    int watch = -1; // its file in watch.cpp, -1 for none (see changed())
    unsigned seen = 0; // the generation of that file the payload is
    std::uint64_t serial = 0; // which payload it is (slot_serial())
};

struct ResourceKey {
    std::string_view name;
    ResourceKind kind;
    int font_size;

    bool operator==(const ResourceKey &) const = default;
};

struct ResourceKeyHash {
    std::size_t operator()(const ResourceKey &key) const {
        const auto name = std::hash<std::string_view>{}(key.name);
        return (name * 31 + static_cast<unsigned>(key.kind)) * 31 +
            static_cast<unsigned>(key.font_size);
    }
};

ResourceKey key_of(const SlotData &slot) {
    return { slot.name, slot.kind, slot.font_size };
}

// A global handle first assigned in main() can be destroyed after the
// table. Its final release must not dereference a slot that has been freed.
bool table_destroyed = false;

struct ResourceTable {
    Slots<std::unique_ptr<SlotData>> slots;
    std::unordered_multimap<ResourceKey, SlotKey, ResourceKeyHash> names;
    ResourceTable() = default;
    ResourceTable(const ResourceTable &) = delete;
    ResourceTable &operator=(const ResourceTable &) = delete;
    ResourceTable(ResourceTable &&) = delete;
    ResourceTable &operator=(ResourceTable &&) = delete;
    ~ResourceTable() { table_destroyed = true; }
};

ResourceTable &table() {
    // A global initializer in another translation unit may load before main().
    static ResourceTable instance;
    return instance;
}

void unload_payload(const SlotData &slot) {
    // The one place in the framework where an Unload* is called. Everywhere
    // else, a resource going out of scope is what does it.
    void *p = slot.payload.get();
    if (p == nullptr) return;
    switch (slot.kind) {
        case ResourceKind::TEXTURE:
            UnloadTexture(*static_cast<Texture2D *>(p));
            break;
        case ResourceKind::IMAGE:
            UnloadImage(*static_cast<::Image *>(p));
            break;
        case ResourceKind::FONT:
            UnloadFont(*static_cast<::Font *>(p));
            break;
        case ResourceKind::SOUND:
            UnloadSound(*static_cast<::Sound *>(p));
            break;
        case ResourceKind::MUSIC:
            UnloadMusicStream(*static_cast<::Music *>(p));
            break;
        case ResourceKind::SHADER:
            UnloadShader(*static_cast<::Shader *>(p));
            break;
        case ResourceKind::RENDER_TEXTURE:
            UnloadRenderTexture(*static_cast<RenderTexture2D *>(p));
            break;
        case ResourceKind::SHEET: {
            // The texture is raylib's to unload; the frame and tag tables are
            // vectors and go with the SheetData when the shared_ptr lets go.
            const auto *sheet = static_cast<const rmp::SheetData *>(p);
            if (sheet->texture.id != 0) UnloadTexture(sheet->texture);
            break;
        }
    }
}

// What a key leads to; empty when that is gone, or the table is.
SlotData *find(SlotKey key) {
    if (table_destroyed) return nullptr;
    ResourceTable &all = table();
    if (!all.slots.holds(key)) return nullptr;
    SlotData *const found = all.slots.at(key.index).get();
    RMP_INVARIANT(found != nullptr && found->refs > 0,
                  "what a key finds is there because somebody holds it");
    return found;
}

// The end of a resource: off the name index, unloaded, and its place free.
void let_go(unsigned index) {
    ResourceTable &all = table();
    const SlotData &slot = *all.slots.at(index);
    if (slot.named) {
        [[maybe_unused]] const std::size_t before = all.names.size();
        const auto [first, end] = all.names.equal_range(key_of(slot));
        for (auto it = first; it != end; ++it) {
            if (it->second.index != index) continue;
            all.names.erase(it);
            break;
        }
        RMP_INVARIANT(all.names.size() + 1 == before, "what has a name is found by it");
    }
    unload_payload(slot);
    all.slots.drop(index).reset();
    all.slots.give_back(index);
}

// How many payloads there have been.
struct {
    std::uint64_t adopted = 0;
} payloads;

// A sheet's names have stable storage in its immutable payload. Keep the
// first index for duplicate names, just like scanning the tags in file order.
void index_tags(SlotData &slot) {
    if (slot.kind != ResourceKind::SHEET) return;
    const SheetData &sheet = *static_cast<const SheetData *>(slot.payload.get());
    slot.tags = std::make_unique<TagIndex>();
    for (int i = 0; i < sheet.tag_count(); ++i) {
        slot.tags->try_emplace(sheet.tag(i).name, i);
    }
}

} // namespace

SlotKey acquire_named(ResourceKind kind, std::string_view name, int font_size) {
    if (table_destroyed) return {};
    // The older of that name, when there are two.
    SlotKey hit;
    const auto [first, end] =
        table().names.equal_range(ResourceKey{ name, kind, font_size });
    for (auto it = first; it != end; ++it) {
        if (!hit || slot_serial(it->second) < slot_serial(hit)) hit = it->second;
    }
    retain(hit); // of none: nothing, and the caller loads it and calls adopt_named()
    return hit;
}

SlotKey adopt_owned(ResourceKind kind, std::shared_ptr<void> payload) {
    if (payload == nullptr || table_destroyed) return {};
    const SlotKey key = table().slots.take();
    auto slot = std::make_unique<SlotData>();
    slot->kind = kind;
    slot->refs = 1;
    slot->payload = std::move(payload);
    slot->serial = ++payloads.adopted;
    index_tags(*slot);
    table().slots.at(key.index) = std::move(slot);
    return key;
}

SlotKey adopt_named_owned(ResourceKind kind, std::string_view name, int font_size,
                          std::shared_ptr<void> payload) {
    const SlotKey key = adopt_owned(kind, std::move(payload));
    SlotData *data = find(key);
    if (data == nullptr) return {};
    data->font_size = font_size;
    data->name = name;
    data->named = true;
    table().names.emplace(key_of(*data), key);
    return key;
}

void retain(SlotKey key) {
    if (SlotData *data = find(key)) ++data->refs;
}

void release(SlotKey key) {
    SlotData *data = find(key);
    if (data == nullptr) return;
    --data->refs;
    if (data->refs == 0) let_go(key.index);
}

const std::shared_ptr<void> &payload(SlotKey key) {
    static const std::shared_ptr<void> NONE;
    const SlotData *data = find(key);
    return data != nullptr ? data->payload : NONE;
}

std::string_view name_of(SlotKey key) {
    const SlotData *data = find(key);
    return data != nullptr ? std::string_view(data->name) : std::string_view{};
}

void watch_slot(SlotKey key, int watch) {
    watch_slot(key, watch, rmp::assets::detail::watch_generation(watch));
}

void watch_slot(SlotKey key, int watch, unsigned seen) {
    SlotData *data = find(key);
    if (data == nullptr) return;
    data->watch = watch;
    data->seen = seen;
}

int slot_watch(SlotKey key) {
    const SlotData *data = find(key);
    return data != nullptr ? data->watch : -1;
}

bool slot_watched(SlotKey key) { return slot_watch(key) >= 0; }

bool slot_changed(SlotKey key) {
    const SlotData *data = find(key);
    if (data == nullptr || data->watch < 0) return false;
    // 0: the watch list was cleared under it (a test's forget_watched()).
    const unsigned generation = rmp::assets::detail::watch_generation(data->watch);
    return generation != 0 && generation != data->seen;
}

int sheet_tag_index(SlotKey key, std::string_view name) {
    const SlotData *data = find(key);
    if (data == nullptr || name.empty() || !data->tags) return -1;
    const auto found = data->tags->find(name);
    return found == data->tags->end() ? -1 : found->second;
}

std::uint64_t slot_serial(SlotKey key) {
    const SlotData *data = find(key);
    return data != nullptr ? data->serial : 0;
}

bool replace_payload(SlotKey key, std::shared_ptr<void> payload) {
    SlotData *data = find(key);
    if (payload == nullptr || data == nullptr) return false;
    // The old one is unloaded first, by the one function that unloads, and
    // the slot keeps its name, its count and its handles: every one of them
    // reads the new payload on its next raw().
    unload_payload(*data);
    data->tags.reset();
    data->payload = std::move(payload);
    data->serial = ++payloads.adopted;
    index_tags(*data);
    if (data->watch >= 0) data->seen = rmp::assets::detail::watch_generation(data->watch);
    return true;
}

std::size_t texture_bytes(const Texture2D &texture) {
    std::size_t bytes = 0;
    for (int level = 0; level < texture.mipmaps; ++level) {
        const int width = std::max(1, texture.width >> level);
        const int height = std::max(1, texture.height >> level);
        bytes += static_cast<std::size_t>(
            std::max(0, GetPixelDataSize(width, height, texture.format)));
    }
    return bytes;
}

namespace {

void count_texture(ResourceCensus &census, const Texture2D &texture,
                   std::string_view name) {
    const std::size_t bytes = texture_bytes(texture);
    ++census.textures;
    census.texture_bytes += bytes;
    if (bytes > census.largest_bytes) {
        census.largest_bytes = bytes;
        census.largest_width = texture.width;
        census.largest_height = texture.height;
        census.largest_name.assign(name);
    }
}

// What a render texture, a sound and an image weigh, beside a texture's.
std::size_t render_texture_bytes(const RenderTexture2D &target) {
    // The depth raylib gives a render texture: a 24-bit renderbuffer, taken
    // as four bytes a pixel, as drivers store it.
    const std::size_t depth = target.depth.id == 0
        ? 0
        : static_cast<std::size_t>(target.depth.width) *
            static_cast<std::size_t>(target.depth.height) * 4;
    return texture_bytes(target.texture) + depth;
}

std::size_t sound_bytes(const ::Sound &sound) {
    return static_cast<std::size_t>(sound.frameCount) * sound.stream.channels *
        (sound.stream.sampleSize / 8);
}

std::size_t image_bytes(const ::Image &image) {
    return static_cast<std::size_t>(
        std::max(0, GetPixelDataSize(image.width, image.height, image.format)));
}

// The payload a slot holds, as what its kind says it is.
template <class T> const T &held(const SlotData &slot) {
    return *static_cast<const T *>(slot.payload.get());
}

void count_payload(ResourceCensus &census, const SlotData &slot) {
    switch (slot.kind) {
        case ResourceKind::TEXTURE:
            count_texture(census, held<Texture2D>(slot), slot.name);
            break;
        case ResourceKind::SHEET:
            count_texture(census, held<rmp::SheetData>(slot).texture, slot.name);
            break;
        case ResourceKind::RENDER_TEXTURE:
            ++census.render_textures;
            census.render_texture_bytes +=
                render_texture_bytes(held<RenderTexture2D>(slot));
            break;
        case ResourceKind::FONT:
            ++census.fonts;
            census.font_bytes += texture_bytes(held<::Font>(slot).texture);
            break;
        case ResourceKind::SHADER:
            ++census.shaders;
            break;
        case ResourceKind::SOUND:
            ++census.sounds;
            census.sound_bytes += sound_bytes(held<::Sound>(slot));
            break;
        case ResourceKind::MUSIC:
            ++census.music;
            break;
        case ResourceKind::IMAGE:
            ++census.images;
            census.image_bytes += image_bytes(held<::Image>(slot));
            break;
    }
}

} // namespace

ResourceCensus resource_census() {
    ResourceCensus census;
    if (table_destroyed) return census;
    const auto &slots = table().slots;
    for (unsigned i = 0; i < slots.size(); ++i) {
        if (slots.taken(i)) count_payload(census, *slots.at(i));
    }
    return census;
}

int live_count() {
    if (table_destroyed) return 0;
    const auto &slots = table().slots;
    int n = 0;
    for (unsigned i = 0; i < slots.size(); ++i) n += slots.taken(i) ? 1 : 0;
    return n;
}

int ref_count(std::string_view name) {
    if (table_destroyed) return 0;
    const auto &slots = table().slots;
    int n = 0;
    for (unsigned i = 0; i < slots.size(); ++i) {
        if (slots.taken(i) && slots.at(i)->named && slots.at(i)->name == name)
            n += slots.at(i)->refs;
    }
    return n;
}

void release_all() {
    if (table_destroyed) return;
    // Called from rmp::assets::shutdown(), which the entry point runs BEFORE
    // the window closes. A texture released after CloseWindow() is a write to a
    // GL context that no longer exists. A handle that outlives this finds
    // nothing: see the note at the top.
    for (unsigned i = 0; i < table().slots.size(); ++i) {
        if (table().slots.taken(i)) let_go(i);
    }
    RMP_INVARIANT(table().names.empty(), "a name does not outlive what it named");
}

} // namespace rmp::detail
